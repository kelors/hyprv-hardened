#pragma once
// HyprV Hardnd: clone a VM (full or linked, current state or a checkpoint).
// Hyper-V has no "clone" API; the work is done by Hyper-V's own PowerShell
// cmdlets (export/import with a new id, or a new VM with differencing disks).
// The script (src/resources/clone-vm.ps1) is embedded in the executable and
// fed to powershell.exe on stdin, so no script file lives next to the app.

#include <functional>
#include <string>
#include <vector>

namespace hyprv::app::vm
{
    struct CloneRequest
    {
        std::wstring sourceGuid;        // VM id
        std::wstring snapshotGuid;      // empty = current state
        std::wstring name;
        std::wstring destination;       // empty = Hyper-V host defaults
        bool linked = false;
        bool includeSnapshots = false;  // full clone of the current state only
        bool newMacs = true;
        bool start = false;
    };

    struct CloneResult
    {
        bool ok = false;
        std::wstring newGuid;
        std::wstring error;                 // a code (NAME_EXISTS...) or Hyper-V's message
        std::vector<std::wstring> warnings; // codes (TEMP_LEFT...), possibly with detail
    };

    // Blocking (minutes for a full clone of a big disk): call from a worker
    // thread. `progress(percent, stage)` is called on that same thread.
    CloneResult RunClone(CloneRequest const& req,
                         std::function<void(int, std::wstring const&)> const& progress);
}
