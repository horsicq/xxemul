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
    Result run(uint64_t budget, uint64_t &executed);
    bool pushKey(uint8_t byte);
    const std::string &error() const { return error_; }
    int exitCode() const { return exitCode_; }
    xxemul *cpu() const { return cpu_.get(); }

private:
    using Fcb = std::array<uint8_t, 36>;
    using FileName = std::array<uint8_t, 11>;
    struct DirectoryFile {
        FileName name;
        std::filesystem::path path;
    };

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

    std::vector<DirectoryFile> files() const;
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
    std::filesystem::path drive_;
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
    uint8_t user_ = 0;
    bool readOnly_ = false;
    bool exited_ = false;
    int exitCode_ = 0;
    std::string error_;
};

} // namespace xxemul_cpm_detail

#endif
