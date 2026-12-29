#ifndef XXEMUL_CPM_INTERNAL_H
#define XXEMUL_CPM_INTERNAL_H

#include <xxemul/xxemul_cpm.h>

extern "C" {
#include "../xxemul_fat.h"
}

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace xxemul_cpm_detail {

class CpmMachine {
public:
    enum class Result { Running, Input, Exited, Error };
    bool load(const std::filesystem::path &program, const std::filesystem::path &drive,
              const std::vector<std::string> &arguments, uint32_t cpu, xxemul_output_callback output, void *outputContext,
              const std::string &imagePath = {}, bool imageWritable = false);
    void setMounts(std::array<std::filesystem::path, 16> mounts) { mounts_ = std::move(mounts); }
    Result run(uint64_t budget, uint64_t &executed);
    bool pushKey(uint8_t byte);
    const std::string &error() const { return error_; }
    int exitCode() const { return exitCode_; }
    xxemul *cpu() const { return cpu_.get(); }
    /* Machine save-state: the Z80 core, its memory and the BDOS state below.
     * Files are opened per BDOS call, so there are no host handles to restore. */
    xxemul_status saveState(const char *path, char *error, size_t errorSize) const;
    xxemul_status loadState(const char *path, char *error, size_t errorSize);

    /* Guest addresses of the system. A DPB is followed by its DPH, 16 bytes later. */
    struct Layout {
        uint16_t bdos;       /* the word at 0006h: the end of program memory */
        uint16_t bios;       /* one address for each BIOS call */
        uint16_t disk;       /* disk parameter block */
        uint16_t allocation; /* allocation vector */
    };

private:
    using Fcb = std::array<uint8_t, 36>;
    using FileName = std::array<uint8_t, 11>;
    struct DirectoryFile {
        FileName name;
        std::filesystem::path path;
    };

    /* The BDOS/console state stored beside the core in a state file. */
    struct Snapshot {
        std::deque<uint8_t> keys;
        std::vector<DirectoryFile> search;
        uint64_t searchPosition = 0;
        uint32_t searchExtent = 0;
        uint64_t lineLength = 0;
        uint16_t dma = 0x80;
        uint8_t user = 0;
        bool readOnly = false;
        bool exited = false;
        int32_t exitCode = 0;
        bool valid = false;
        bool firstVersion = false;
    };
    std::vector<uint8_t> snapshotBytes() const;
    static bool parseSnapshot(const uint8_t *bytes, size_t size, Snapshot &snapshot);
    static int acceptSnapshot(void *context, const void *extra, size_t size);

    static std::array<uint8_t, 5> clockNow();
    Result bdos(xxemul_z80_state &registers);
    Result bios(xxemul_z80_state &registers);
    Result returnToGuest(xxemul_z80_state &registers);
    Result readLine(uint16_t address);
    Result fail(std::string message);
    Result exit();
    bool read(uint16_t address, void *bytes, size_t size) const;
    bool write(uint16_t address, const void *bytes, size_t size) const;
    uint8_t takeKey();
    void put(uint8_t byte) const;

    /* The files of the active drive that match a name, which may have '?'. */
    std::vector<DirectoryFile> files(const FileName &pattern) const;
    uint16_t fileCall(uint8_t function, uint16_t address);
    uint16_t findNext();
    uint16_t transferRecord(uint8_t function, const DirectoryFile &entry, Fcb &fcb);
    /* FAT disk-image backend for drive A (set when an image is mounted). */
    std::vector<FileName> imageNames() const;
    std::unique_ptr<xx_io_device, int (*)(xx_io_device *)> imageOpen(const FileName &name, unsigned flags) const;
    int64_t imageSize(const FileName &name) const;
    static FileName parseName(std::string name);
    static bool validName(const FileName &name, bool wildcard);
    static std::string formatName(const FileName &name);
    static bool matches(const FileName &pattern, const FileName &name);
    static uint32_t sequentialRecord(const Fcb &fcb);
    static void setSequentialRecord(Fcb &fcb, uint32_t record, uint32_t totalRecords);

    std::unique_ptr<xxemul, decltype(&xxemul_destroy)> cpu_{nullptr, xxemul_destroy};
    bool drivePresent(unsigned drive) const { return drive == 0 || (drive < mounts_.size() && !mounts_[drive].empty()); }
    /* The host folder and image of the drive that the current BDOS call uses. */
    const std::filesystem::path &folder() const { return activeDrive_ ? mounts_[activeDrive_] : drive_; }
    bool onImage() const { return activeDrive_ == 0 && image_ != nullptr; }
    uint16_t loginVector() const;

    Layout layout_; /* set by create, and by a loaded state */
    std::filesystem::path drive_;
    std::array<std::filesystem::path, 16> mounts_; /* B: through P: at 1..15 */
    unsigned currentDrive_ = 0;
    unsigned activeDrive_ = 0;
    std::unique_ptr<xxemul_fat, decltype(&xxemul_fat_close)> image_{nullptr, xxemul_fat_close};
    bool imageWritable_ = false;
    xxemul_output_callback output_ = nullptr;
    void *outputContext_ = nullptr;
    std::deque<uint8_t> keys_;
    std::vector<DirectoryFile> search_;
    size_t searchPosition_ = 0;
    uint32_t searchExtent_ = 0;
    size_t lineLength_ = 0;
    uint16_t dma_ = 0x80;
    uint8_t filler_ = 0x1a; /* follows the last byte of a host file in its record; set by load */
    uint8_t user_ = 0;
    bool readOnly_ = false;
    bool exited_ = false;
    int exitCode_ = 0;
    std::string error_;
};

} // namespace xxemul_cpm_detail

#endif
