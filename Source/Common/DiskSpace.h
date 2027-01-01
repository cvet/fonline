// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

struct DiskSpaceShortage
{
    string Path {};
    uint64_t RequiredBytes {};
    optional<uint64_t> AvailableBytes {}; // Empty when the system refused a write that its own free space figure allows
};

// The volume lacks room while the installed files are sound, so it must not be answered with a reinstall
class DiskSpaceException final : public BaseEngineException
{
public:
    explicit DiskSpaceException(DiskSpaceShortage shortage) noexcept;

    [[nodiscard]] auto GetShortage() const noexcept -> const DiskSpaceShortage& { return _shortage; }

private:
    DiskSpaceShortage _shortage;
};

// Empty when the volume has room or cannot say; a directory not created yet is answered by its nearest existing parent
auto FindDiskSpaceShortage(string_view dir, uint64_t required_bytes) -> optional<DiskSpaceShortage>;
// Tells a write that failed on a full volume from any other failure
auto DiagnoseFailedDiskWrite(string_view dir, uint64_t required_bytes, bool out_of_space = false) -> optional<DiskSpaceShortage>;
void VerifyDiskSpace(string_view dir, uint64_t required_bytes);
void ThrowIfDiskWriteLackedSpace(string_view dir, uint64_t required_bytes, bool out_of_space = false);
// Lets a test fill the volume without writing to it: every check sees at most this much free space until it is lifted
void LimitAvailableDiskSpaceForTests(optional<uint64_t> limit) noexcept;
auto MakeDiskSpaceMessage(const DiskSpaceShortage& shortage, string_view message_template = {}) -> string;

FO_END_NAMESPACE
