#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

#ifdef __vita__
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include <algorithm>
#else
#include <fstream>
#include <limits>
#include <system_error>
#endif

namespace kazarov {

/**
 * A file read at absolute 64-bit offsets, such as a data archive of several gigabytes.
 *
 * On the PS Vita the C++ streams and stat use newlib's 32-bit off_t and cannot reach past 2 GiB, so there the file is
 * read through sceIo, whose offsets are 64-bit. Elsewhere it is an ordinary std::ifstream. Not safe for concurrent use:
 * give each thread its own, or guard it.
 */
class RandomAccessFile {
public:
    RandomAccessFile() = default;
    explicit RandomAccessFile(const std::filesystem::path &path) { Open(path); }
    RandomAccessFile(const RandomAccessFile &) = delete;
    RandomAccessFile &operator=(const RandomAccessFile &) = delete;
    ~RandomAccessFile() { Close(); }

    /**
     * Opens the file for reading, closing any file already open; returns whether it opened.
     */
    bool Open(const std::filesystem::path &path) {
        Close();
        path_ = path;
#ifdef __vita__
        fd_ = sceIoOpen(path.string().c_str(), SCE_O_RDONLY, 0);
        return fd_ >= 0;
#else
        file_.open(path, std::ios::binary);
        return file_.is_open();
#endif
    }

    bool IsOpen() const {
#ifdef __vita__
        return fd_ >= 0;
#else
        return file_.is_open();
#endif
    }

    void Close() {
#ifdef __vita__
        if (fd_ >= 0) {
            sceIoClose(fd_);
            fd_ = -1;
        }
#else
        if (file_.is_open()) {
            file_.close();
        }
#endif
    }

    /**
     * Reads exactly out.size() bytes starting offset bytes into the file; returns false on any shortfall or error.
     */
    bool ReadAt(std::uint64_t offset, std::span<std::uint8_t> out) {
#ifdef __vita__
        if (fd_ < 0 || offset > static_cast<std::uint64_t>(INT64_MAX)) {
            return false;
        }
        for (std::size_t done = 0; done < out.size();) {
            const auto chunk = static_cast<SceSize>(std::min<std::size_t>(out.size() - done, std::size_t{1} << 30));
            const int  got = sceIoPread(fd_, out.data() + done, chunk, static_cast<SceOff>(offset + done));
            if (got <= 0) {
                return false;
            }
            done += static_cast<std::size_t>(got);
        }
        return true;
#else
        if (!file_.is_open() || offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            return false;
        }
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size()));
        return file_ && static_cast<std::size_t>(file_.gcount()) == out.size();
#endif
    }

    /**
     * The file's size in bytes, or nothing when it cannot be found.
     */
    std::optional<std::uint64_t> Size() const {
#ifdef __vita__
        SceIoStat stat{};
        if (fd_ < 0 || sceIoGetstatByFd(fd_, &stat) < 0 || stat.st_size < 0) {
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(stat.st_size);
#else
        std::error_code error;
        const auto      size = std::filesystem::file_size(path_, error);
        return error ? std::nullopt : std::optional<std::uint64_t>(size);
#endif
    }

private:
    std::filesystem::path path_; /**< The file opened, for its size. */
#ifdef __vita__
    int fd_ = -1; /**< SceUID from sceIoOpen, or negative when not open. */
#else
    std::ifstream file_; /**< The open file. */
#endif
};

} // namespace kazarov
