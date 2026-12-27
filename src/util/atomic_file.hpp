#pragma once

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace cc
{

// Writes `text` to a temporary file next to `path`, syncs it and renames it over `path`. On any
// error (a full volume, too) the file at `path` stays as it was. Returns the error, empty when done.
[[nodiscard]] inline std::string writeFileAtomic(std::string const& path, std::string const& text)
{
    auto const tmp = path + ".tmp";
    int const fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return "cannot open " + tmp + ": " + std::strerror(errno);
    std::size_t off = 0;
    bool ok = true;
    while (ok && off < text.size())
    {
        auto const n = ::write(fd, text.data() + off, text.size() - off);
        if (n > 0) off += static_cast<std::size_t>(n);
        else ok = n < 0 && errno == EINTR;
    }
    ok = ok && ::fsync(fd) == 0;
    int error = errno;
    if (::close(fd) != 0 && ok)
    {
        ok = false;
        error = errno;
    }
    if (ok && ::rename(tmp.c_str(), path.c_str()) == 0) return {};
    if (ok) error = errno;
    ::unlink(tmp.c_str());
    return "cannot write " + path + ": " + std::strerror(error);
}

} // namespace cc
