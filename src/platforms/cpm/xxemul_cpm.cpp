#include "xxemul_cpm_internal.h"
#include "../../xxemul_z80_fast.h"

#include <cdisasm/cdisasm_z80.h>
#include <xxfclib/io/xx_io.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <sstream>
#include <utility>

namespace xxemul_cpm_detail {
namespace {

namespace fs = std::filesystem;

constexpr uint16_t programEntry = 0x0100;
constexpr uint16_t dmaDefault = 0x0080;
/* A program gets all memory below the BDOS entry, so everything the system
 * needs is packed into the last page. The BIOS table must start a page. */
constexpr CpmMachine::Layout currentLayout{0xfefc, 0xff34, 0xff48, 0xff70};
/* Saved states of version 1 hold a guest with these addresses. */
constexpr CpmMachine::Layout firstLayout{0xf100, 0xfe40, 0xf400, 0xf200};
constexpr uint16_t biosTable = 0xff00;
constexpr unsigned biosCallCount = 17;
constexpr uint16_t stackTop = currentLayout.bdos - 2;
constexpr size_t recordSize = 128;
constexpr uint32_t driveRecords = 65536;
constexpr uint16_t fileError = 0xff;

using FileDevice = std::unique_ptr<xx_io_device, decltype(&xx_io_close)>;

FileDevice openFile(const fs::path &path, const char *mode)
{
#ifdef _WIN32
    return {xx_io_file_open_w(path.c_str(), mode), xx_io_close};
#else
    return {xx_io_file_open(path.c_str(), mode), xx_io_close};
#endif
}

uint8_t upper(uint8_t byte)
{
    return byte >= 'a' && byte <= 'z' ? static_cast<uint8_t>(byte - 'a' + 'A') : byte;
}

bool validCharacter(uint8_t byte, bool wildcard)
{
    if (byte == '?') return wildcard;
    constexpr char reserved[] = "\"*+,./:;<=>[\\]|";
    return byte > ' ' && byte < 0x7f && std::strchr(reserved, byte) == nullptr;
}

bool reservedDevice(const std::string &name)
{
    const auto base = name.substr(0, name.find('.'));
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || base == "CONIN$" || base == "CONOUT$") return true;
    return base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) &&
           base[3] >= '0' && base[3] <= '9';
}

std::array<uint8_t, 3> jump(uint16_t target)
{
    return {0xc3, static_cast<uint8_t>(target), static_cast<uint8_t>(target >> 8)};
}

uint32_t recordsFor(uint64_t bytes)
{
    return static_cast<uint32_t>(std::min<uint64_t>(driveRecords, bytes / recordSize + (bytes % recordSize != 0)));
}

bool directFile(const fs::path &path, const fs::path &parent)
{
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || error) return false;
    const auto absolute = fs::canonical(path, error);
    if (error || absolute.parent_path() != parent) return false;
    return fs::hard_link_count(path, error) == 1 && !error;
}

} // namespace

bool CpmMachine::load(const fs::path &program, const fs::path &drive, const std::vector<std::string> &arguments,
                      uint32_t cpu, xxemul_output_callback output, void *outputContext,
                      const std::string &imagePath, bool imageWritable)
{
    cpu_.reset();
    error_.clear();
    keys_.clear();
    search_.clear();
    searchPosition_ = 0;
    searchExtent_ = 0;
    lineLength_ = 0;
    dma_ = dmaDefault;
    user_ = 0;
    currentDrive_ = activeDrive_ = 0;
    readOnly_ = false;
    layout_ = currentLayout;
    exited_ = false;
    exitCode_ = 0;
    output_ = output;
    outputContext_ = outputContext;

    image_.reset();
    imageWritable_ = false;
    if (!imagePath.empty()) {
        /* Drive A: is served from a FAT disk image, not a host directory. */
#ifdef _WIN32
        xx_io_device *device = xx_io_file_open_w(fs::u8path(imagePath).c_str(), imageWritable ? "r+b" : "rb");
#else
        xx_io_device *device = xx_io_file_open(imagePath.c_str(), imageWritable ? "r+b" : "rb");
#endif
        if (!device) { fail("Cannot open CP/M disk image " + imagePath); return false; }
        image_.reset(xxemul_fat_open(device, imageWritable ? 1 : 0));
        if (!image_) { xx_io_close(device); fail("Cannot mount CP/M disk image (not a FAT volume) " + imagePath); return false; }
        imageWritable_ = imageWritable;
    } else {
        std::error_code ioError;
        drive_ = fs::canonical(drive.empty() ? fs::path(".") : drive, ioError);
        if (ioError || !fs::is_directory(drive_, ioError) || ioError) {
            fail("Cannot open CP/M drive A directory");
            return false;
        }
    }

    const auto image = openFile(program, "rb");
    constexpr size_t maxProgram = stackTop - programEntry - 256;
    const auto size = image ? xx_io_total_size(image.get()) : -1;
    if (size <= 0 || size > static_cast<int64_t>(maxProgram)) {
        fail("CP/M program must be a readable COM file of 1 to " + std::to_string(maxProgram) + " bytes");
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (xx_io_read(image.get(), bytes.data(), bytes.size()) != size) {
        fail("Cannot read CP/M program");
        return false;
    }
    // Host files need not end on a record. CP/M text ends with 1Ah, but the Cowgol tokeniser takes only zeros
    // after the text. Its own message tells it from other programs, also under another file name.
    constexpr char cowgolTokeniser[] = "unparsable byte 0x";
    filler_ = std::search(bytes.begin(), bytes.end(), cowgolTokeniser, cowgolTokeniser + sizeof cowgolTokeniser - 1) != bytes.end() ? 0 : 0x1a;

    xxemul_config config{};
    config.arch = XXEMUL_ARCH_Z80;
    config.mode = XXEMUL_MODE_Z80_16;
    config.entry_address = programEntry;
    config.region_size = 0x10000;
    const uint8_t zero = 0;
    config.code = &zero;
    config.code_size = 1;
    xxemul_status status;
    cpu_.reset(xxemul_create_cpu(&config, cpu, &status));
    if (!cpu_) {
        fail(std::string("Cannot initialize CP/M CPU: ") + xxemul_status_string(status));
        return false;
    }

    // CP/M 2.2 keeps its command processor in the 2 KiB below the BDOS, so a program does not find zeros there.
    // The Pascal/Z optimizer pasopt.com reads such a byte and never ends if it is zero.
    std::array<uint8_t, 0x800> commandProcessor;
    commandProcessor.fill(0x7f); // LD A,A: a program that runs past its end still reaches the BDOS and ends.
    write(static_cast<uint16_t>(layout_.bdos - commandProcessor.size()), commandProcessor.data(), commandProcessor.size());

    const auto warmBoot = jump(biosTable + 3);
    const auto bdosJump = jump(layout_.bdos);
    write(0, warmBoot.data(), warmBoot.size());
    write(5, bdosJump.data(), bdosJump.size());
    for (unsigned index = 0; index < biosCallCount; ++index) {
        const auto vector = jump(static_cast<uint16_t>(layout_.bios + index));
        write(static_cast<uint16_t>(biosTable + 3 * index), vector.data(), vector.size());
    }
    // 26 sectors per track, 2 KiB blocks, 2 MiB disk, 128 directory entries.
    // A bigger disk needs a bigger allocation vector, which costs program memory.
    constexpr std::array<uint8_t, 15> dpb{26, 0, 4, 15, 0, 0xff, 0x03, 127, 0, 0xc0, 0, 0, 0, 0, 0};
    write(layout_.disk, dpb.data(), dpb.size());
    // The directory buffer is only for raw sectors, which a directory mount has not.
    constexpr std::array<uint8_t, 16> dph{
        0, 0, 0, 0, 0, 0, 0, 0,
        dmaDefault & 0xff, dmaDefault >> 8,
        currentLayout.disk & 0xff, currentLayout.disk >> 8,
        0, 0, currentLayout.allocation & 0xff, currentLayout.allocation >> 8};
    write(layout_.disk + 16, dph.data(), dph.size());

    std::string tail;
    for (const auto &argument : arguments) {
        if (tail.size() > 126 || argument.size() > 126 - tail.size()) {
            fail("CP/M command tail is limited to 127 bytes including argument separators");
            return false;
        }
        tail += ' ';
        for (auto byte : argument) tail += static_cast<char>(upper(static_cast<uint8_t>(byte)));
    }
    const uint8_t tailSize = static_cast<uint8_t>(tail.size());
    const uint8_t carriageReturn = '\r';
    write(dmaDefault, &tailSize, 1);
    write(dmaDefault + 1, tail.data(), tail.size());
    write(static_cast<uint16_t>(dmaDefault + 1 + tail.size()), &carriageReturn, 1);
    // 127 bytes can consume all of page zero. The terminator at 0100h then
    // overlaps the first byte of the program and is superseded by the load.
    write(programEntry, bytes.data(), bytes.size());

    for (size_t i = 0; i < 2; ++i) {
        std::string operand = i < arguments.size() ? arguments[i] : "";
        operand = operand.substr(0, operand.find_first_of(" \t"));
        uint8_t driveCode = 0;
        if (operand.size() > 1 && operand[1] == ':') {
            const auto letter = upper(static_cast<uint8_t>(operand[0]));
            driveCode = letter >= 'A' && letter <= 'P' ? static_cast<uint8_t>(letter - 'A' + 1) : 0xff;
            operand.erase(0, 2);
        }
        const auto name = parseName(std::move(operand));
        const auto fcbAddress = static_cast<uint16_t>(0x5c + 16 * i);
        write(fcbAddress, &driveCode, 1);
        write(fcbAddress + 1, name.data(), name.size());
    }

    xxemul_z80_state registers{};
    xxemul_get_z80_state(cpu_.get(), &registers);
    registers.sp = stackTop;
    constexpr std::array<uint8_t, 2> returnAddress{}; // The last RET of a program goes to the warm boot at 0000h.
    write(stackTop, returnAddress.data(), returnAddress.size());
    xxemul_set_z80_state(cpu_.get(), &registers);
    return true;
}

CpmMachine::Result CpmMachine::run(uint64_t budget, uint64_t &executed)
{
    executed = 0;
    if (!error_.empty() || !cpu_) return Result::Error;
    if (exited_) return Result::Exited;
    while (executed < budget) {
        executed += xxemul_z80_run_fast_until(cpu_.get(), budget - executed,
                                              layout_.bdos, layout_.bios, biosCallCount);
        if (executed == budget) break;
        xxemul_z80_state registers{};
        xxemul_get_z80_state(cpu_.get(), &registers);
        Result result;
        if (registers.pc == layout_.bdos) {
            result = bdos(registers);
        } else if (registers.pc >= layout_.bios && registers.pc < layout_.bios + biosCallCount) {
            result = bios(registers);
        } else {
            const auto status = xxemul_step(cpu_.get(), nullptr);
            if (status == XXEMUL_STATUS_HALTED) {
                result = exit();
            } else if (status != XXEMUL_STATUS_OK) {
                std::ostringstream message;
                char opcode[128]{};
                xxemul_format_current(cpu_.get(), opcode, sizeof opcode);
                message << "CP/M CPU at 0x" << std::hex << registers.pc << ": " << xxemul_status_string(status);
                if (*opcode) message << " (" << opcode << ')';
                result = fail(message.str());
            } else {
                result = Result::Running;
            }
        }
        if (result != Result::Input) ++executed;
        if (result != Result::Running) return result;
    }
    return Result::Running;
}

bool CpmMachine::pushKey(uint8_t byte)
{
    if (keys_.size() >= 4096) return false;
    keys_.push_back(byte);
    return true;
}

namespace {
void putLe(std::vector<uint8_t> &out, uint64_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

struct SnapshotReader {
    const uint8_t *bytes;
    size_t size;
    size_t offset = 0;
    bool failed = false;
    uint64_t le(unsigned count)
    {
        uint64_t value = 0;
        if (failed || count > size - offset) {
            failed = true;
            return 0;
        }
        for (unsigned i = 0; i < count; ++i) value |= static_cast<uint64_t>(bytes[offset + i]) << (8 * i);
        offset += count;
        return value;
    }
    const uint8_t *take(size_t count)
    {
        if (failed || count > size - offset) {
            failed = true;
            return nullptr;
        }
        const uint8_t *start = bytes + offset;
        offset += count;
        return start;
    }
};

constexpr char snapshotMagic[4] = {'C', 'P', 'M', 'S'};
constexpr uint32_t snapshotVersion = 2; // 1 had other system addresses, see firstLayout.
} // namespace

/* "CPMS", u32 version, u16 DMA, u8 user, u8 read-only, u8 exited, u32 exit code,
 * u64 line length, u64 search position, u32 search extent, u32 key count + keys,
 * u32 search count + (11-byte name, u32 length, UTF-8 host path) each. */
std::vector<uint8_t> CpmMachine::snapshotBytes() const
{
    std::vector<uint8_t> out(snapshotMagic, snapshotMagic + 4);
    putLe(out, layout_.bdos == firstLayout.bdos ? 1 : snapshotVersion, 4);
    putLe(out, dma_, 2);
    out.push_back(static_cast<uint8_t>(user_ | (currentDrive_ << 4)));
    out.push_back(readOnly_ ? 1 : 0);
    out.push_back(exited_ ? 1 : 0);
    putLe(out, static_cast<uint32_t>(exitCode_), 4);
    putLe(out, lineLength_, 8);
    putLe(out, searchPosition_, 8);
    putLe(out, searchExtent_, 4);
    putLe(out, keys_.size(), 4);
    out.insert(out.end(), keys_.begin(), keys_.end());
    putLe(out, search_.size(), 4);
    for (const auto &entry : search_) {
        const auto encoded = entry.path.u8string();
        out.insert(out.end(), entry.name.begin(), entry.name.end());
        putLe(out, encoded.size(), 4);
        for (auto byte : encoded) out.push_back(static_cast<uint8_t>(byte));
    }
    return out;
}

bool CpmMachine::parseSnapshot(const uint8_t *bytes, size_t size, Snapshot &snapshot)
{
    SnapshotReader in{bytes, size};
    const uint8_t *magic = in.take(4);
    if (!magic || std::memcmp(magic, snapshotMagic, 4) != 0) return false;
    const auto version = in.le(4);
    if (version < 1 || version > snapshotVersion) return false;
    snapshot.firstVersion = version == 1;
    snapshot.dma = static_cast<uint16_t>(in.le(2));
    snapshot.user = static_cast<uint8_t>(in.le(1));
    snapshot.readOnly = in.le(1) != 0;
    snapshot.exited = in.le(1) != 0;
    snapshot.exitCode = static_cast<int32_t>(static_cast<uint32_t>(in.le(4)));
    snapshot.lineLength = in.le(8);
    snapshot.searchPosition = in.le(8);
    snapshot.searchExtent = static_cast<uint32_t>(in.le(4));
    const auto keyCount = static_cast<size_t>(in.le(4));
    const uint8_t *keys = in.take(keyCount);
    if (in.failed || keyCount > 4096) return false;
    snapshot.keys.assign(keys, keys + keyCount);
    const auto searchCount = static_cast<size_t>(in.le(4));
    if (in.failed || searchCount > 65536) return false;
    for (size_t i = 0; i < searchCount; ++i) {
        DirectoryFile entry;
        const uint8_t *name = in.take(entry.name.size());
        const auto length = static_cast<size_t>(in.le(4));
        const uint8_t *path = in.take(length);
        if (in.failed) return false;
        std::copy(name, name + entry.name.size(), entry.name.begin());
        entry.path = std::filesystem::u8path(std::string(reinterpret_cast<const char *>(path), length));
        snapshot.search.push_back(std::move(entry));
    }
    if (in.failed || in.offset != in.size || snapshot.searchPosition > snapshot.search.size() || snapshot.lineLength > 255) return false;
    snapshot.valid = true;
    return true;
}

int CpmMachine::acceptSnapshot(void *context, const void *extra, size_t size)
{
    try {
        return extra && parseSnapshot(static_cast<const uint8_t *>(extra), size, *static_cast<Snapshot *>(context));
    } catch (...) {
        return 0;
    }
}

xxemul_status CpmMachine::saveState(const char *path, char *error, size_t errorSize) const
{
    if (!cpu_) return XXEMUL_STATUS_INVALID_ARGUMENT;
    const auto bytes = snapshotBytes();
    return xxemul_save_state_ex(cpu_.get(), path, bytes.data(), bytes.size(), error, errorSize);
}

xxemul_status CpmMachine::loadState(const char *path, char *error, size_t errorSize)
{
    if (!cpu_) return XXEMUL_STATUS_INVALID_ARGUMENT;
    Snapshot snapshot;
    /* The core validates the file and asks acceptSnapshot before it changes anything. */
    const auto status = xxemul_load_state_ex(cpu_.get(), path, acceptSnapshot, &snapshot, error, errorSize);
    if (status != XXEMUL_STATUS_OK) return status;
    keys_ = std::move(snapshot.keys);
    search_ = std::move(snapshot.search);
    searchPosition_ = static_cast<size_t>(snapshot.searchPosition);
    searchExtent_ = snapshot.searchExtent;
    lineLength_ = static_cast<size_t>(snapshot.lineLength);
    layout_ = snapshot.firstVersion ? firstLayout : currentLayout;
    dma_ = snapshot.dma;
    user_ = snapshot.user & 15;
    currentDrive_ = drivePresent(snapshot.user >> 4) ? snapshot.user >> 4 : 0;
    readOnly_ = snapshot.readOnly;
    exited_ = snapshot.exited;
    exitCode_ = snapshot.exitCode;
    error_.clear();
    return XXEMUL_STATUS_OK;
}

CpmMachine::Result CpmMachine::fail(std::string message)
{
    error_ = std::move(message);
    return Result::Error;
}

CpmMachine::Result CpmMachine::exit()
{
    exited_ = true;
    return Result::Exited;
}

bool CpmMachine::read(uint16_t address, void *bytes, size_t size) const
{
    auto *output = static_cast<uint8_t *>(bytes);
    const auto first = std::min<size_t>(size, 0x10000 - address);
    return (!first || xxemul_read_memory(cpu_.get(), address, output, first) == XXEMUL_STATUS_OK) &&
           (first == size || xxemul_read_memory(cpu_.get(), 0, output + first, size - first) == XXEMUL_STATUS_OK);
}

bool CpmMachine::write(uint16_t address, const void *bytes, size_t size) const
{
    const auto *input = static_cast<const uint8_t *>(bytes);
    const auto first = std::min<size_t>(size, 0x10000 - address);
    return (!first || xxemul_write_memory(cpu_.get(), address, input, first) == XXEMUL_STATUS_OK) &&
           (first == size || xxemul_write_memory(cpu_.get(), 0, input + first, size - first) == XXEMUL_STATUS_OK);
}

uint8_t CpmMachine::takeKey()
{
    const auto key = keys_.front();
    keys_.pop_front();
    return key;
}

void CpmMachine::put(uint8_t byte) const
{
    if (output_) output_(outputContext_, 1, &byte, 1);
}

CpmMachine::Result CpmMachine::returnToGuest(xxemul_z80_state &registers)
{
    uint8_t address[2];
    if (!read(static_cast<uint16_t>(registers.sp), address, sizeof address)) return fail("Cannot read CP/M return address");
    registers.pc = address[0] | (address[1] << 8);
    registers.sp = (registers.sp + 2) & 0xffff;
    if (xxemul_set_z80_state(cpu_.get(), &registers) != XXEMUL_STATUS_OK) return fail("Cannot restore CP/M registers");
    return Result::Running;
}

CpmMachine::Result CpmMachine::readLine(uint16_t address)
{
    uint8_t maximum;
    if (!read(address, &maximum, 1)) return fail("Cannot read CP/M console buffer");
    while (!keys_.empty()) {
        const auto byte = takeKey();
        if (byte == '\r' || byte == '\n') {
            const auto length = static_cast<uint8_t>(lineLength_);
            write(static_cast<uint16_t>(address + 1), &length, 1);
            lineLength_ = 0;
            put('\r');
            return Result::Running;
        }
        if (byte == 3 && !lineLength_) return exit();
        if (byte == '\b' || byte == 0x7f) {
            if (lineLength_) {
                --lineLength_;
                put('\b');
                put(' ');
                put('\b');
            }
        } else if (lineLength_ < maximum) {
            write(static_cast<uint16_t>(address + 2 + lineLength_), &byte, 1);
            ++lineLength_;
            put(byte);
        }
    }
    return Result::Input;
}

/* Day number (1 = 1 January 1978), then hour, minute and second in BCD. */
std::array<uint8_t, 5> CpmMachine::clockNow()
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &now) != 0) local = {};
#else
    if (localtime_r(&now, &local) == nullptr) local = {};
#endif
    const int years = std::max(local.tm_year - 78, 0);
    const int day = years * 365 + (years + 1) / 4 + local.tm_yday + 1; // Good until 2099.
    const auto bcd = [](int value) { return static_cast<uint8_t>(value / 10 * 16 + value % 10); };
    return {static_cast<uint8_t>(day), static_cast<uint8_t>(day >> 8), bcd(local.tm_hour), bcd(local.tm_min), bcd(std::min(local.tm_sec, 59))};
}

CpmMachine::Result CpmMachine::bdos(xxemul_z80_state &registers)
{
    const auto function = static_cast<uint8_t>(registers.bc);
    const auto parameter = static_cast<uint16_t>(registers.de);
    const auto character = static_cast<uint8_t>(parameter);
    uint16_t result = 0;
    switch (function) {
    case 0: return exit();
    case 1: case 3:
        if (keys_.empty()) return Result::Input;
        result = takeKey();
        if (function == 1) put(static_cast<uint8_t>(result));
        break;
    case 2: case 4: case 5: put(character); break;
    case 6:
        if (character == 0xff) result = keys_.empty() ? 0 : takeKey();
        else put(character);
        break;
    case 7: {
        uint8_t byte;
        read(3, &byte, 1);
        result = byte;
        break;
    }
    case 8: write(3, &character, 1); break;
    case 9: {
        size_t length = 0;
        for (; length < 0x10000; ++length) {
            uint8_t byte;
            read(static_cast<uint16_t>(parameter + length), &byte, 1);
            if (byte == '$') break;
            put(byte);
        }
        if (length == 0x10000) return fail("CP/M console string has no '$' terminator");
        break;
    }
    case 10: {
        const auto status = readLine(parameter);
        if (status != Result::Running) return status;
        break;
    }
    case 11: result = keys_.empty() ? 0 : 0xff; break;
    case 12: result = 0x22; break;
    case 13:
        dma_ = dmaDefault;
        readOnly_ = false;
        currentDrive_ = 0;
        search_.clear();
        searchPosition_ = 0;
        searchExtent_ = 0;
        break;
    case 14:
        if (drivePresent(character)) currentDrive_ = character;
        else result = fileError;
        break;
    case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22: case 23:
    case 30: case 33: case 34: case 35: case 36: case 40:
        result = fileCall(function, parameter);
        break;
    case 24: result = loginVector(); break;
    case 25: result = static_cast<uint16_t>(currentDrive_); break;
    case 26: dma_ = parameter; break;
    case 27: result = layout_.allocation; break;
    case 28: readOnly_ = true; break;
    case 29: result = readOnly_ ? loginVector() : 0; break;
    case 31: result = layout_.disk; break;
    case 32:
        if (character != 0xff && character < 16) {
            user_ = character;
            write(4, &user_, 1);
        }
        result = user_;
        break;
    case 37:
        if (parameter & 1) readOnly_ = false;
        break;
    case 45: // Error mode affects physical disk errors; a directory mount returns logical file statuses only.
        break;
    case 102: // The CP/M 2.2 directory has no CP/M Plus timestamp or password record.
        result = fileError;
        break;
    case 108: // CP/M Plus program return code, used by some CP/M 2.2-compatible compilers.
        if (parameter == 0xffff) result = static_cast<uint16_t>(exitCode_);
        else exitCode_ = parameter;
        break;
    case 105: case 155: { // Date and time of CP/M Plus (seconds in A) and of MP/M (seconds stored too).
        const auto clock = clockNow();
        write(parameter, clock.data(), function == 155 ? 5 : 4);
        result = clock[4];
        break;
    }
    default:
        return fail("Unsupported CP/M BDOS function " + std::to_string(function));
    }
    registers.a = static_cast<uint8_t>(result);
    registers.bc = (registers.bc & 0xff) | (result & 0xff00);
    registers.hl = result;
    return returnToGuest(registers);
}

CpmMachine::Result CpmMachine::bios(xxemul_z80_state &registers)
{
    const auto function = registers.pc - layout_.bios;
    switch (function) {
    case 0: case 1: return exit();
    case 2: registers.a = keys_.empty() ? 0 : 0xff; break;
    case 3: case 7:
        if (keys_.empty()) return Result::Input;
        registers.a = takeKey();
        break;
    case 4: case 5: case 6: put(static_cast<uint8_t>(registers.bc)); break;
    case 8: case 10: case 11: break;
    case 9: registers.hl = drivePresent(uint8_t(registers.bc)) ? layout_.disk + 16 : 0; break;
    case 12: dma_ = static_cast<uint16_t>(registers.bc); break;
    case 13: case 14: registers.a = 1; break; // No raw sectors for a directory mount.
    case 15: registers.a = 0xff; break;
    case 16: registers.hl = registers.bc; break;
    default: return fail("Unsupported CP/M BIOS function " + std::to_string(function));
    }
    return returnToGuest(registers);
}

CpmMachine::FileName CpmMachine::parseName(std::string name)
{
    FileName result;
    result.fill(' ');
    const auto dot = name.find('.');
    const auto baseSize = std::min(name.size(), dot);
    if (baseSize == 0 || baseSize > 8 || (dot != std::string::npos && name.size() - dot - 1 > 3)) {
        return result;
    }
    for (size_t field = 0; field < 2; ++field) {
        if (field && dot == std::string::npos) break;
        const auto start = field ? dot + 1 : 0;
        const auto count = field ? name.size() - start : baseSize;
        const auto offset = field ? 8 : 0;
        const auto capacity = field ? 3 : 8;
        for (size_t i = 0; i < count; ++i) {
            const auto byte = upper(static_cast<uint8_t>(name[start + i]));
            if (byte == '*') {
                std::fill(result.begin() + offset + i, result.begin() + offset + capacity, '?');
                break;
            }
            result[offset + i] = byte;
        }
    }
    return result;
}

bool CpmMachine::validName(const FileName &name, bool wildcard)
{
    if (name[0] == ' ') return false;
    for (size_t field = 0; field < 2; ++field) {
        bool padding = false;
        for (size_t index = field ? 8 : 0, end = field ? 11 : 8; index < end; ++index) {
            if (name[index] == ' ') padding = true;
            else if (padding || !validCharacter(name[index], wildcard)) return false;
        }
    }
    return !reservedDevice(formatName(name));
}

std::string CpmMachine::formatName(const FileName &name)
{
    std::string result;
    for (size_t index = 0; index < 8 && name[index] != ' '; ++index) result += static_cast<char>(name[index]);
    if (name[8] != ' ') {
        result += '.';
        for (size_t index = 8; index < 11 && name[index] != ' '; ++index) result += static_cast<char>(name[index]);
    }
    return result;
}

bool CpmMachine::matches(const FileName &pattern, const FileName &name)
{
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != '?' && pattern[i] != name[i]) return false;
    }
    return true;
}

uint16_t CpmMachine::loginVector() const
{
    unsigned vector = 0;
    for (unsigned drive = 0; drive < mounts_.size(); ++drive)
        if (drivePresent(drive)) vector |= 1u << drive;
    return static_cast<uint16_t>(vector);
}

std::vector<CpmMachine::DirectoryFile> CpmMachine::files(const FileName &pattern) const
{
    std::vector<DirectoryFile> entries;
    if (user_ != 0) return entries;
    if (onImage()) {
        for (const auto &name : imageNames())
            if (matches(pattern, name)) entries.push_back({name, {}});
        return entries;
    }
    std::error_code error;
    for (fs::directory_iterator item(folder(), error), end; !error && item != end; item.increment(error)) {
        const auto path = item->path();
        const auto utf8 = path.filename().u8string();
        const std::string spelling(utf8.begin(), utf8.end());
        const auto name = parseName(spelling);
        // The checks of directFile open the file, so other files are left out first.
        if (!matches(pattern, name) || !validName(name, false) || !directFile(path, folder())) continue;
        auto normalized = spelling;
        for (auto &byte : normalized) byte = static_cast<char>(upper(static_cast<uint8_t>(byte)));
        if (formatName(name) == normalized) entries.push_back({name, path});
    }
    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) { return left.name < right.name; });
    // Two host names that map to the same FCB are ambiguous on case-sensitive hosts.
    std::vector<DirectoryFile> unique;
    for (size_t i = 0; i < entries.size();) {
        size_t next = i + 1;
        while (next < entries.size() && entries[next].name == entries[i].name) ++next;
        if (next == i + 1) unique.push_back(std::move(entries[i]));
        i = next;
    }
    return unique;
}

uint32_t CpmMachine::sequentialRecord(const Fcb &fcb)
{
    const auto extent = static_cast<uint32_t>((fcb[12] & 0x1f) | ((fcb[14] & 0x3f) << 5));
    return extent * 128 + (fcb[32] & 0x7f);
}

void CpmMachine::setSequentialRecord(Fcb &fcb, uint32_t record, uint32_t totalRecords)
{
    const auto extent = record / 128;
    fcb[12] = static_cast<uint8_t>(extent & 0x1f);
    fcb[14] = static_cast<uint8_t>((fcb[14] & 0xc0) | (extent >> 5));
    fcb[32] = static_cast<uint8_t>(record % 128);
    const uint32_t start = extent * 128;
    fcb[15] = totalRecords > start ? static_cast<uint8_t>(std::min<uint32_t>(128, totalRecords - start)) : 0;
}

uint16_t CpmMachine::findNext()
{
    while (searchPosition_ < search_.size()) {
        const auto &entry = search_[searchPosition_];
        std::error_code error;
        const bool fromImage = entry.path.empty(); // The search may be on another drive than this call.
        if (!fromImage && !directFile(entry.path, entry.path.parent_path())) {
            ++searchPosition_;
            searchExtent_ = 0;
            continue;
        }
        const int64_t bytes = fromImage ? imageSize(entry.name) : static_cast<int64_t>(fs::file_size(entry.path, error));
        if (bytes < 0 || error) return fileError;
        const auto records = recordsFor(static_cast<uint64_t>(bytes));
        std::array<uint8_t, recordSize> directory;
        directory.fill(0xe5);
        Fcb extent{};
        std::copy(entry.name.begin(), entry.name.end(), extent.begin() + 1);
        setSequentialRecord(extent, searchExtent_ * 128, records);
        std::copy_n(extent.begin(), 32, directory.begin());
        ++searchExtent_;
        if (searchExtent_ * 128 >= records) {
            searchExtent_ = 0;
            ++searchPosition_;
        }
        return write(dma_, directory.data(), directory.size()) ? 0 : fileError;
    }
    return fileError;
}

std::vector<CpmMachine::FileName> CpmMachine::imageNames() const
{
    std::vector<FileName> names;
    if (user_ != 0 || !image_) return names;
    xxemul_fat_dir *dir = nullptr;
    if (xxemul_fat_opendir(image_.get(), "", &dir) != XXEMUL_FAT_OK) return names;
    xxemul_fat_entry entry;
    while (xxemul_fat_readdir(dir, &entry) == XXEMUL_FAT_OK) {
        if (entry.attributes & (XXEMUL_FAT_ATTR_VOLUME | XXEMUL_FAT_ATTR_DIRECTORY)) continue;
        if (entry.name[0] == '.') continue;
        const auto name = parseName(std::string(entry.name));
        if (validName(name, false)) names.push_back(name);
    }
    xxemul_fat_closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}

std::unique_ptr<xx_io_device, int (*)(xx_io_device *)> CpmMachine::imageOpen(const FileName &name, unsigned flags) const
{
    xxemul_fat_file *file = nullptr;
    if (!image_ || xxemul_fat_file_open(image_.get(), formatName(name).c_str(), flags, &file) != XXEMUL_FAT_OK)
        return {nullptr, xx_io_close};
    return {xxemul_fat_file_as_io(file), xx_io_close};
}

int64_t CpmMachine::imageSize(const FileName &name) const
{
    xxemul_fat_entry entry;
    if (!image_ || xxemul_fat_stat(image_.get(), formatName(name).c_str(), &entry) != XXEMUL_FAT_OK) return -1;
    return static_cast<int64_t>(entry.size);
}

uint16_t CpmMachine::transferRecord(uint8_t function, const DirectoryFile &entryFile, Fcb &fcb)
{
    const bool random = function >= 33;
    const bool writing = function == 21 || function == 34 || function == 40;
    const auto record = random ? uint32_t(fcb[33] | (fcb[34] << 8) | (fcb[35] << 16)) : sequentialRecord(fcb);
    if (record >= driveRecords) return random ? 6 : (writing ? 2 : 1);
    if (writing && readOnly_) return 2;
    auto device = onImage() ? imageOpen(entryFile.name, writing ? (XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE) : XXEMUL_FAT_O_READ)
                         : openFile(entryFile.path, writing ? "r+b" : "rb");
    if (!device) return fileError;
    const auto bytes = xx_io_total_size(device.get());
    const int64_t offset = int64_t(record) * recordSize;
    if (bytes < 0 || xx_io_seek64(device.get(), offset, SEEK_SET) != 0) return fileError;
    std::array<uint8_t, recordSize> buffer;
    if (writing) {
        if (!read(dma_, buffer.data(), buffer.size())) return fileError;
        if (function == 40 && offset > bytes) {
            const std::array<uint8_t, 4096> zeros{};
            if (xx_io_seek64(device.get(), bytes, SEEK_SET) != 0) return fileError;
            for (int64_t remaining = offset - bytes; remaining > 0;) {
                const auto count = std::min<int64_t>(remaining, zeros.size());
                if (xx_io_write(device.get(), zeros.data(), static_cast<size_t>(count)) != count) return 2;
                remaining -= count;
            }
        }
        if (xx_io_write(device.get(), buffer.data(), buffer.size()) != static_cast<int64_t>(buffer.size()) ||
            xx_io_close(device.release()) != 0) return 2;
    } else {
        if (offset >= bytes) return 1;
        buffer.fill(filler_);
        const auto count = std::min<int64_t>(bytes - offset, buffer.size());
        if (xx_io_read(device.get(), buffer.data(), static_cast<size_t>(count)) != count || !write(dma_, buffer.data(), buffer.size())) return fileError;
    }
    const auto total = recordsFor(std::max(bytes, writing ? offset + static_cast<int64_t>(recordSize) : bytes));
    setSequentialRecord(fcb, random ? record : record + 1, total);
    return 0;
}

uint16_t CpmMachine::fileCall(uint8_t function, uint16_t address)
{
    if (function == 18) return findNext();
    Fcb fcb{};
    const auto size = function >= 33 ? fcb.size() : size_t{33};
    if (!read(address, fcb.data(), size)) return fileError;
    const auto nameAt = [&](size_t offset) {
        FileName name;
        for (size_t i = 0; i < name.size(); ++i) name[i] = upper(fcb[offset + i] & 0x7f);
        return name;
    };
    const auto name = nameAt(1);
    const bool wildcard = function == 17 || function == 19;
    const bool wholeDirectory = function == 17 && fcb[0] == '?';
    if (!wholeDirectory && (fcb[0] > mounts_.size() || !validName(name, wildcard))) return fileError;
    activeDrive_ = wholeDirectory || fcb[0] == 0 ? currentDrive_ : fcb[0] - 1u;
    if (!drivePresent(activeDrive_)) return fileError;
    if (function == 36) {
        const auto record = sequentialRecord(fcb);
        fcb[33] = static_cast<uint8_t>(record);
        fcb[34] = static_cast<uint8_t>(record >> 8);
        fcb[35] = static_cast<uint8_t>(record >> 16);
        return write(static_cast<uint16_t>(address + 33), fcb.data() + 33, 3) ? 0 : fileError;
    }
    FileName everything;
    everything.fill('?');
    auto entries = files(wholeDirectory ? everything : name);
    if (function == 17) {
        search_.clear();
        searchPosition_ = 0;
        searchExtent_ = 0;
        search_ = std::move(entries);
        return findNext();
    }
    if (function == 19) {
        if (readOnly_) return fileError;
        bool removed = false;
        for (const auto &entry : entries) {
            std::error_code error;
            if (onImage()) { if (xxemul_fat_unlink(image_.get(), formatName(entry.name).c_str()) == XXEMUL_FAT_OK) removed = true; }
            else if (directFile(entry.path, folder()) && fs::remove(entry.path, error)) removed = true;
        }
        return removed ? 0 : fileError;
    }
    if (user_ != 0) return fileError;
    const auto entry = entries.begin(); // No wildcard from here on: the one file of this name, if any.
    if (function == 22) {
        if (readOnly_ || entry != entries.end()) return fileError;
        if (onImage()) {
            auto device = imageOpen(name, XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_EXCL);
            if (!device || xx_io_close(device.release()) != 0) return fileError;
        } else {
            auto device = openFile(folder() / formatName(name), "wbx");
            if (!device || xx_io_close(device.release()) != 0) return fileError;
        }
        std::fill(fcb.begin() + 12, fcb.begin() + 33, uint8_t{0});
        return write(address, fcb.data(), 33) ? 0 : fileError;
    }
    if (entry == entries.end() || (!onImage() && !directFile(entry->path, folder()))) return fileError;
    if (function == 16) return 0; // Every record is committed before the next BDOS call.
    if (function == 23) {
        const auto target = nameAt(17); // CP/M 2.2 ignores the drive byte of the new name.
        if (readOnly_ || !validName(target, false)) return fileError;
        if (target == name) return 0;
        if (!files(target).empty()) return fileError;
        if (onImage())
            return xxemul_fat_rename(image_.get(), formatName(name).c_str(), formatName(target).c_str()) == XXEMUL_FAT_OK ? 0 : fileError;
        const auto destination = folder() / formatName(target);
#ifdef _WIN32
        return xx_io_file_replace_w(entry->path.c_str(), destination.c_str(), false) ? 0 : fileError;
#else
        return xx_io_file_replace_a(entry->path.c_str(), destination.c_str(), false) ? 0 : fileError;
#endif
    }
    if (function == 30) return fileError; // CP/M attributes are not stored by a host directory.
    if (function == 15 || function == 35) {
        std::error_code error;
        const int64_t bytes = onImage() ? imageSize(entry->name) : static_cast<int64_t>(fs::file_size(entry->path, error));
        if (bytes < 0 || error) return fileError;
        const auto records = recordsFor(static_cast<uint64_t>(bytes));
        if (function == 35) {
            fcb[33] = static_cast<uint8_t>(records);
            fcb[34] = static_cast<uint8_t>(records >> 8);
            fcb[35] = static_cast<uint8_t>(records >> 16);
            return write(static_cast<uint16_t>(address + 33), fcb.data() + 33, 3) ? 0 : fileError;
        }
        fcb[14] = 0; // CP/M 2.2 opens in module 0; programs leave other values here.
        const auto start = sequentialRecord(fcb) & ~uint32_t{127};
        if (start && start >= records) return fileError;
        fcb[13] = 0;
        std::fill(fcb.begin() + 16, fcb.begin() + 32, uint8_t{0});
        setSequentialRecord(fcb, start, records);
        return write(address, fcb.data(), 33) ? 0 : fileError;
    }
    const auto result = transferRecord(function, *entry, fcb);
    if (result != 0) return result;
    return write(address, fcb.data(), size) ? 0 : fileError;
}

} // namespace xxemul_cpm_detail

struct xxemul_cpm {
    xxemul_cpm_detail::CpmMachine machine;
    char unexpectedError[256]{};
};

static void cpm_set_error(char *error, size_t errorSize, const char *message)
{
    if (error && errorSize) std::snprintf(error, errorSize, "%s", message);
}

xxemul_cpm *xxemul_cpm_create(const xxemul_cpm_config *config, xxemul_output_callback output, void *context,
                              char *error, size_t errorSize)
{
    cpm_set_error(error, errorSize, "");
    if (!config || !config->program_path || !*config->program_path || (config->argument_count && !config->arguments)) {
        cpm_set_error(error, errorSize, "Invalid CP/M configuration");
        return nullptr;
    }
    uint32_t cpu;
    switch (config->cpu) {
    case XXEMUL_CPM_CPU_Z80: cpu = CDISASM_Z80_CPU_Z80; break;
    case XXEMUL_CPM_CPU_8080: cpu = CDISASM_Z80_CPU_8080; break;
    default:
        cpm_set_error(error, errorSize, "Unsupported CP/M processor");
        return nullptr;
    }
    try {
        std::vector<std::string> arguments;
        for (size_t i = 0; i < config->argument_count; ++i) {
            if (!config->arguments[i]) {
                cpm_set_error(error, errorSize, "Invalid CP/M argument");
                return nullptr;
            }
            arguments.emplace_back(config->arguments[i]);
        }
        namespace fs = std::filesystem;
        const auto drive = config->working_directory ? fs::u8path(config->working_directory) : fs::path{};
        auto emulator = std::make_unique<xxemul_cpm>();
        std::array<fs::path, 16> mounts;
        for (size_t i = 0; i < mounts.size(); ++i) {
            if (!config->mounts[i] || !*config->mounts[i]) continue;
            std::error_code mountError;
            if (i) mounts[i] = fs::canonical(fs::u8path(config->mounts[i]), mountError);
            if (!i || mountError || !fs::is_directory(mounts[i], mountError) || mountError) {
                const std::string message = std::string("Cannot mount CP/M drive ") + static_cast<char>('A' + i) + ": from '" + config->mounts[i] + "'";
                cpm_set_error(error, errorSize, message.c_str());
                return nullptr;
            }
        }
        emulator->machine.setMounts(std::move(mounts));
        const std::string imagePath = config->image_path ? config->image_path : std::string{};
        if (!emulator->machine.load(fs::u8path(config->program_path), drive, arguments, cpu, output, context,
                                    imagePath, config->image_writable != 0)) {
            cpm_set_error(error, errorSize, emulator->machine.error().c_str());
            return nullptr;
        }
        return emulator.release();
    } catch (const std::exception &exception) {
        cpm_set_error(error, errorSize, exception.what());
    } catch (...) {
        cpm_set_error(error, errorSize, "Failed to create CP/M emulator");
    }
    return nullptr;
}

void xxemul_cpm_destroy(xxemul_cpm *emulator)
{
    delete emulator;
}

xxemul_cpm_result xxemul_cpm_run(xxemul_cpm *emulator, uint64_t instructionLimit, uint64_t *executed)
{
    if (executed) *executed = 0;
    if (!emulator || *emulator->unexpectedError) return XXEMUL_CPM_FAILED;
    try {
        uint64_t count;
        using Result = xxemul_cpm_detail::CpmMachine::Result;
        switch (emulator->machine.run(instructionLimit, executed ? *executed : count)) {
        case Result::Running: return XXEMUL_CPM_RUNNING;
        case Result::Input: return XXEMUL_CPM_WAITING;
        case Result::Exited: return XXEMUL_CPM_EXITED;
        case Result::Error: return XXEMUL_CPM_FAILED;
        }
    } catch (const std::exception &exception) {
        cpm_set_error(emulator->unexpectedError, sizeof emulator->unexpectedError, exception.what());
    } catch (...) {
        cpm_set_error(emulator->unexpectedError, sizeof emulator->unexpectedError, "CP/M execution failed");
    }
    return XXEMUL_CPM_FAILED;
}

int xxemul_cpm_push_key(xxemul_cpm *emulator, uint8_t byte)
{
    try {
        return emulator && emulator->machine.pushKey(byte);
    } catch (...) {
        return 0;
    }
}

const char *xxemul_cpm_error(const xxemul_cpm *emulator)
{
    if (!emulator) return "Invalid CP/M emulator";
    return *emulator->unexpectedError ? emulator->unexpectedError : emulator->machine.error().c_str();
}

int xxemul_cpm_exit_code(const xxemul_cpm *emulator)
{
    return emulator ? emulator->machine.exitCode() : -1;
}

xxemul *xxemul_cpm_get_cpu(xxemul_cpm *emulator)
{
    return emulator ? emulator->machine.cpu() : nullptr;
}

xxemul_status xxemul_cpm_save_state(xxemul_cpm *emulator, const char *path, char *error, size_t errorSize)
{
    cpm_set_error(error, errorSize, "");
    if (!emulator || !path) return XXEMUL_STATUS_INVALID_ARGUMENT;
    try {
        return emulator->machine.saveState(path, error, errorSize);
    } catch (...) {
        cpm_set_error(error, errorSize, "Failed to save the CP/M machine state");
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
}

xxemul_status xxemul_cpm_load_state(xxemul_cpm *emulator, const char *path, char *error, size_t errorSize)
{
    cpm_set_error(error, errorSize, "");
    if (!emulator || !path) return XXEMUL_STATUS_INVALID_ARGUMENT;
    try {
        const auto status = emulator->machine.loadState(path, error, errorSize);
        if (status == XXEMUL_STATUS_OK) emulator->unexpectedError[0] = '\0';
        return status;
    } catch (...) {
        cpm_set_error(error, errorSize, "Failed to load the CP/M machine state");
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
}
