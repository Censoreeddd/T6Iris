#include "StdInclude.hpp"
#include "Functions.hpp"

#include "Addresses.hpp"

namespace IWXMVM::T6::Functions
{
    Structures::dvar_t* FindDvar(std::string_view name)
    {
        const std::string nameString{name};
        const char* namePointer = nameString.c_str();
        const auto Dvar_FindVar = GetGameAddresses().Dvar_FindVar();
        Structures::dvar_t* dvar = nullptr;

        // Dvar_FindVar takes the name in eax; it saves esi and edi itself
#if defined(_MSC_VER)
        __asm
        {
            mov eax, namePointer
            call Dvar_FindVar
            mov dvar, eax
        }
#else
        asm volatile("call *%1" : "=a"(dvar) : "r"(Dvar_FindVar), "a"(namePointer) : "ecx", "edx", "memory", "cc");
#endif
        return dvar;
    }

    void Cbuf_AddText(std::string command)
    {
        LOG_DEBUG("Executing command \"{0}\"", command);
        command.append("\n");

        typedef void(__cdecl * Cbuf_AddText_t)(int localClientNum, const char* text);
        const auto Cbuf_AddText = reinterpret_cast<Cbuf_AddText_t>(GetGameAddresses().Cbuf_AddText());
        Cbuf_AddText(0, command.c_str());
    }

    std::int32_t GetKeyCatchers()
    {
        return *reinterpret_cast<const volatile std::int32_t*>(GetGameAddresses().keyCatchers());
    }
}  // namespace IWXMVM::T6::Functions
