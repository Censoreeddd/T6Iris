#pragma once
#include "StdInclude.hpp"

// What a patch in the middle of one of the game's functions is made of: a function of machine code the game is made to
// call (Stub, written a byte at a time into memory that can run), and the game's own code written over (WriteGameCode).
// Camera.cpp's sun flare gates and Exposure.cpp's exposure offset are made of them.
namespace IWXMVM::T6::CodeStub
{
    // A function of machine code that the game is made to call, written a byte at a time
    class Stub
    {
       public:
        explicit Stub(std::size_t capacity)
            : capacity(capacity),
              start(static_cast<std::uint8_t*>(
                  VirtualAlloc(nullptr, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)))
        {
        }
        bool Ok() const
        {
            return start && !overflowed;
        }
        std::uintptr_t Address() const
        {
            return reinterpret_cast<std::uintptr_t>(start);
        }
        Stub& Byte(std::uint8_t value)
        {
            if (!start || size >= capacity)
                overflowed = true;
            else
                start[size++] = value;
            return *this;
        }
        Stub& Word(std::uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
                Byte(static_cast<std::uint8_t>(value >> (8 * i)));
            return *this;
        }
        // (where a variable is: the stub's instructions name it by its address)
        Stub& At(const volatile void* variable)
        {
            return Word(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(variable)));
        }
        // a jump to the address, as the code is where it's written
        Stub& Jump(std::uintptr_t target)
        {
            Byte(0xE9);
            return Word(static_cast<std::uint32_t>(target - (Address() + size + 4)));
        }
        void Finish()
        {
            if (start)
                FlushInstructionCache(GetCurrentProcess(), start, size);
        }

       private:
        std::size_t capacity = 0;
        std::uint8_t* start = nullptr;
        std::size_t size = 0;
        bool overflowed = false;
    };

    // the game's code at an address written (and the processor told)
    inline bool WriteGameCode(std::uintptr_t at, const std::uint8_t* bytes, std::size_t count)
    {
        DWORD protection = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(at), count, PAGE_EXECUTE_READWRITE, &protection))
            return false;
        std::memcpy(reinterpret_cast<void*>(at), bytes, count);
        VirtualProtect(reinterpret_cast<void*>(at), count, protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), count);
        return true;
    }
}  // namespace IWXMVM::T6::CodeStub
