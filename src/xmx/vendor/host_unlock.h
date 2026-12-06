#pragma once
#include <Windows.h>
#include "runtime_layout.h"
#include <cstdint>
#include <string>
#include <vector>

namespace xess_host_unlock
{
// The frame-count unlock for OptiScaler's own XeFG output (FGOutput xefg), whose
// contexts RTXMFG leaves untracked. runtime_layout.h discovers the verified SDK 3.x
// instruction families and maps these reference RVAs into the actual loaded pair.
//  - fg 0x1A45C2: the override clamp, mov [rdi+16Ch],1 -> generated;
//  - fg 0x1A517D: the default ceiling, mov ebx,3 -> generated;
//  - fg 0x20973B: the reported maximum, mov eax,1 -> generated;
//  - fg 0x21B86B: Dynamic MFG. The live count setter (0x21B860) re-initializes the whole pipeline when the
//    count changes to or from 1 (100-350 ms on the caller's thread, and 1 gets the 2x model); both compares are made
//    to never match, so every live count runs on the pipeline created at capacity. 2x then comes from the model that
//    serves the other counts (the ported MFG model: its t=1/2 frame).
//  - ll 0xD1C9:  xellSetGeneratedFramesCount rejects counts above 3, cmp ebx,3 -> generated.
// The override count's offset comes from the discovered family's fields.
// Every site is checked (decoded layout, committed execute-read image page owned by the module,
// exact bytes) before any is written; writes restore the protection and are read back.
// XeLL 1.2.x (SDK 2.1.0/2.1.1, what OptiScaler master pairs its XeFG with when the game
// ships one) has no count gate. Its layout family witnesses the whole setter and binds only its entry
// (0xD1B0); the ll site is left out, that module is not written, and the setter must still match.
inline constexpr uint32_t kLlGate = 0xD1C9;
inline constexpr uint32_t kLlUngatedSetter = 0xD1B0;
struct Site
{
    const char* name;
    bool fg;
    uint32_t rva;
    std::vector<uint8_t> before, after;
};
class Unlock
{
public:
    // All sites or none; throws std::runtime_error with the failing site and reason.
    Unlock(HMODULE fg, HMODULE ll, uint8_t generated);
    ~Unlock() = default; // production keeps it for the process lifetime (contexts may use it)
    Unlock(const Unlock&) = delete;
    Unlock& operator=(const Unlock&) = delete;
};

}
