#pragma once
#include "StdInclude.hpp"
#include "Utilities/Signatures.hpp"

// Patterns were taken from t6mpv43.exe, the executable the Redacted LAN client runs (PE timestamp 0x536E3FB4, SHA-256
// 770318175f0161aa7a1ff0f9a5530336836a99e72900d7608a63973e56004adf), and checked to match once in its image.
// Function names follow T5's and Quake 3's for the same code.
namespace IWXMVM::T6::Signatures
{
    struct T6Addresses
    {
#define Sig IWXMVM::Signatures::Signature < IWXMVM::Signatures::SignatureImpl
#define Lambda IWXMVM::Signatures::Lambdas

        using GAType = IWXMVM::Signatures::GameAddressType;

        // IN_Frame (0x433CB0): activates the mouse while the window is in front, then IN_MouseMove reads the cursor,
        // hands the movement to the client and puts the cursor back in the middle. The same shape as T5's IN_Frame:
        // a dvar's Dvar_GetBool, then PostMessage(hWnd, WM_LBUTTONDOWN, 1, 0) when it's set.
        Sig("?? ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 83 C4 04 84 C0 74 16 8B 0D ?? ?? ?? ?? 6A 00 6A 01 68 01 02 00 00 51 FF 15",
            GAType::Code, 0) > IN_Frame;

#undef Sig
#undef Lambda
    };
}  // namespace IWXMVM::T6::Signatures
