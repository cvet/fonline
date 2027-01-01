// FOnline Engine
// SPDX-License-Identifier: MIT

#include "DiskSpace.h"

FO_BEGIN_NAMESPACE

// A file costs its volume more than its bytes, so a write may fail with this much still reported as free
static constexpr uint64_t DISK_WRITE_OVERHEAD {1024 * 1024};
static constexpr uint64_t BYTES_IN_MEGABYTE {1024 * 1024};

static std::atomic<uint64_t> AvailableSpaceLimit {std::numeric_limits<uint64_t>::max()};

static auto GetNearestAvailableSpace(string_view dir) -> optional<uint64_t>;
static auto GetStorageLocation(string_view path) -> string;

DiskSpaceException::DiskSpaceException(DiskSpaceShortage shortage) noexcept :
    BaseEngineException("DiskSpaceException", nullptr, "Not enough disk space", shortage.Path, shortage.RequiredBytes, shortage.AvailableBytes.value_or(0)),
    _shortage {std::move(shortage)}
{
}

void LimitAvailableDiskSpaceForTests(optional<uint64_t> limit) noexcept
{
    AvailableSpaceLimit = limit.value_or(std::numeric_limits<uint64_t>::max());
}

auto FindDiskSpaceShortage(string_view dir, uint64_t required_bytes) -> optional<DiskSpaceShortage>
{
    FO_TRACE_ZONE(FileSystem);

    auto available {GetNearestAvailableSpace(dir)};

    if (!available.has_value() || *available >= required_bytes) {
        return std::nullopt;
    }

    return DiskSpaceShortage {.Path = string(dir), .RequiredBytes = required_bytes, .AvailableBytes = available};
}

auto DiagnoseFailedDiskWrite(string_view dir, uint64_t required_bytes, bool out_of_space) -> optional<DiskSpaceShortage>
{
    FO_TRACE_ZONE(FileSystem);

    uint64_t required_with_overhead {checked_add(required_bytes, DISK_WRITE_OVERHEAD)};
    auto shortage {FindDiskSpaceShortage(dir, required_with_overhead)};

    if (!shortage.has_value() && out_of_space) {
        shortage = DiskSpaceShortage {.Path = string(dir), .RequiredBytes = required_with_overhead};
    }

    return shortage;
}

void VerifyDiskSpace(string_view dir, uint64_t required_bytes)
{
    if (auto shortage {FindDiskSpaceShortage(dir, required_bytes)}) {
        throw DiskSpaceException(std::move(*shortage));
    }
}

void ThrowIfDiskWriteLackedSpace(string_view dir, uint64_t required_bytes, bool out_of_space)
{
    if (auto shortage {DiagnoseFailedDiskWrite(dir, required_bytes, out_of_space)}) {
        throw DiskSpaceException(std::move(*shortage));
    }
}

auto MakeDiskSpaceMessage(const DiskSpaceShortage& shortage, string_view message_template) -> string
{
    // Subtract before rounding. Even a single missing byte needs a nonzero instruction
    uint64_t bytes {checked_sub(shortage.RequiredBytes, shortage.AvailableBytes.value_or(0))};
    uint64_t megabytes {bytes / BYTES_IN_MEGABYTE + (bytes % BYTES_IN_MEGABYTE != 0 ? 1 : 0)};
    string location {GetStorageLocation(shortage.Path)};

    if (!message_template.empty()) {
        return strex(message_template).replace("{mb}", strex("{}", megabytes)).replace("{volume}", location).str();
    }

    if (shortage.AvailableBytes.has_value()) {
        return strex("Not enough disk space ({}). Free up another {} MB and start the game again.", location, megabytes).str();
    }

    return strex("Not enough disk space ({}). The game needs {} MB of free space to start.", location, megabytes).str();
}

static auto GetNearestAvailableSpace(string_view dir) -> optional<uint64_t>
{
    string probe {fs::resolve_path(dir.empty() ? string_view {"."} : dir)};

    while (true) {
        if (auto available {fs::available_space(probe)}) {
            return std::min(*available, AvailableSpaceLimit.load());
        }

        string parent {strex(probe).extract_dir().str()};

        if (parent.empty() && probe.size() > 1 && probe.front() == '/') {
            parent = "/";
        }

        if (parent.empty() || parent.size() >= probe.size()) {
            return std::nullopt;
        }

        probe = std::move(parent);
    }
}

static auto GetStorageLocation(string_view path) -> string
{
    string resolved {fs::resolve_path(path.empty() ? string_view {"."} : path)};

    // Players know a Windows volume by its letter; elsewhere the mount is not visible in the path
    if (resolved.size() >= 2 && resolved[1] == ':') {
        return resolved.substr(0, 2);
    }

    return resolved;
}

FO_END_NAMESPACE
