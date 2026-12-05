#include "Arm64BlockCompiler.h"
#include "Arm64BlockJit.h"
#include "cache/Arm64BlockCache.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace stone::windows {
namespace {
enum Register : unsigned {
    Ax = 0,
    Cx = 1,
    Dx = 2,
    Bx = 3,
    R8 = 8,
    R9 = 9,
    R10 = 10,
    R11 = 11
};

static_assert(std::is_standard_layout_v<Arm64BlockContext>);

int64_t Signed(uint64_t value, unsigned bits)
{
    return std::bit_cast<int64_t>((value ^ (uint64_t{1} << (bits - 1))) - (uint64_t{1} << (bits - 1)));
}

bool Condition(unsigned condition, unsigned flags)
{
    if (condition >= 14)
        return true;
    const bool n = flags & 8, z = flags & 4, c = flags & 2, v = flags & 1;
    const bool choices[]{z, c, n, v, c && !z, n == v, !z && n == v};
    return choices[condition / 2] != bool(condition & 1);
}

class Compiler : public Arm64BlockCompilation {
public:
    Compiler(uintptr_t pc, uintptr_t bias, std::span<const uint8_t> source, Arm64BlockCompileOptions options)
        : start(pc), bias(bias), source(source), immutable(options.immutable), compactPc(options.compactPc),
          persistent(options.relocatable), stackStoreTrace(options.stackStoreTrace),
          scalarTransfers(options.scalarTransfers)
    {
    }

    void Build()
    {
        Bytes({0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xcb}); // push rbx; shadow space; rbx=context.
        loopStart = code.size();
        Reload();
        const auto limit = std::min(Arm64MaximumBlockInstructions, source.size() / 4);
        for (size_t i = 0; i < limit && !ended; ++i) {
            uint32_t word;
            std::memcpy(&word, source.data() + i * 4, 4);
            if (VectorInstruction(word)) {
                words.push_back(word);
                observed = i + 1;
                continue;
            }
            FlushVectors();
            const auto saved = code.size(), fixes = exits.size(), addresses = relocations.size();
            const bool required = requiresFlags, written = flagsWritten;
            if (!Instruction(word, start + i * 4, static_cast<uint32_t>(i + 1))) {
                code.resize(saved);
                exits.resize(fixes);
                relocations.resize(addresses);
                requiresFlags = required;
                flagsWritten = written;
                observed = i + 1;
                break;
            }
            words.push_back(word);
            observed = i + 1;
        }
        FlushVectors();
        terminates = terminates || ended;
        hasLoop = !repeats.empty();
        static_assert(Arm64MaximumBlockInstructions * 2 <= 127);
        for (const auto& fix : repeats) {
            const auto next = static_cast<uint32_t>(words.size());
            const auto total = next + static_cast<uint32_t>(fix[2]);
            code[fix[0]] = static_cast<uint8_t>(total);
            code[fix[1]] = static_cast<uint8_t>(next);
        }
        if (!ended)
            Finish(start + words.size() * 4, Arm64BlockExit::Continue, static_cast<uint32_t>(words.size()));
        const auto epilogue = code.size();
        Bytes({0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3});
        for (const auto offset : exits)
            Patch(offset, epilogue);
    }

private:
    void Bytes(std::initializer_list<uint8_t> values)
    {
        code.insert(code.end(), values);
    }

    void Immediate(uint64_t value, unsigned bytes)
    {
        for (unsigned i = 0; i < bytes; ++i)
            code.push_back(static_cast<uint8_t>(value >> (i * 8)));
    }

    void Rex(bool wide, unsigned reg, unsigned rm)
    {
        const auto value = static_cast<uint8_t>(0x40 | (wide ? 8 : 0) | ((reg & 8) >> 1) | ((rm & 8) >> 3));
        if (value != 0x40)
            code.push_back(value);
    }

    void Literal(unsigned reg, uint64_t value, bool wide = true)
    {
        Rex(wide, 0, reg);
        code.push_back(static_cast<uint8_t>(0xb8 + (reg & 7)));
        Immediate(value, wide ? 8 : 4);
    }

    void PcLiteral(uintptr_t value)
    {
        Literal(Ax, value);
        if (persistent)
            relocations.push_back(static_cast<uint32_t>(code.size() - 8));
    }

    void Move(unsigned dest, unsigned src, bool wide = true)
    {
        Rex(wide, src, dest);
        Bytes({0x89, static_cast<uint8_t>(0xc0 | ((src & 7) << 3) | (dest & 7))});
    }

    void Address(unsigned reg, unsigned base, size_t offset)
    {
        // Current bases are RBX, R10 and R11, so no SIB is needed. Positive
        // disp8 stops at 127; register/vector bank offsets above it stay disp32.
        const bool small = offset <= 127;
        code.push_back(static_cast<uint8_t>((small ? 0x40 : 0x80) | ((reg & 7) << 3) | (base & 7)));
        Immediate(offset, small ? 1 : 4);
    }

    void Load(unsigned reg, unsigned base, size_t offset, bool wide = true)
    {
        Rex(wide, reg, base);
        code.push_back(0x8b);
        Address(reg, base, offset);
    }

    void Store(unsigned base, size_t offset, unsigned reg, bool wide = true)
    {
        Rex(wide, reg, base);
        code.push_back(0x89);
        Address(reg, base, offset);
    }

    void Field(size_t offset, uint32_t value)
    {
        code.push_back(0xc7);
        Address(0, Bx, offset);
        Immediate(value, 4);
    }

    void Reload()
    {
        Load(R10, Bx, offsetof(Arm64BlockContext, registers));
    }

    void Read(unsigned host, unsigned guest, unsigned width, bool stack = false)
    {
        if (guest != 31)
            Load(host, R10, guest * 8, width == 64);
        else if (stack)
            Load(host, Bx, offsetof(Arm64BlockContext, sp), width == 64);
        else
            Literal(host, 0, false);
    }

    void Write(unsigned guest, unsigned host)
    {
        if (guest != 31)
            Store(R10, guest * 8, host);
    }

    void Binary(uint8_t opcode, unsigned dest, unsigned right, bool wide)
    {
        Rex(wide, right, dest);
        Bytes({opcode, static_cast<uint8_t>(0xc0 | ((right & 7) << 3) | (dest & 7))});
    }

    void ArithmeticImmediate(unsigned dest, uint32_t value, bool subtract, bool wide)
    {
        // ARM's unsigned imm12 (optionally shifted by 12) fits a positive
        // signed imm32. Only 0..127 can use x64's sign-extended imm8 form.
        const bool small = value <= 127;
        Rex(wide, 0, dest);
        Bytes({static_cast<uint8_t>(small ? 0x83 : 0x81),
               static_cast<uint8_t>(0xc0 | (subtract ? 0x28 : 0) | (dest & 7))});
        Immediate(value, small ? 1 : 4);
    }

    void Sse(uint8_t opcode, unsigned dest, unsigned right)
    {
        Bytes({0x66, 0x0f, opcode, static_cast<uint8_t>(0xc0 | (dest << 3) | right)});
    }

    void VectorRead(unsigned host, unsigned guest)
    {
        for (unsigned slot = 0; slot < cachedVectors.size(); ++slot)
            if (cachedVectors[slot] == guest) {
                Sse(0x6f, host, slot + 4);
                return;
            }
        Bytes({0xf3});
        Rex(false, host, R11);
        Bytes({0x0f, 0x6f});
        Address(host, R11, guest * 16);
    }

    void VectorWrite(unsigned guest, unsigned host, bool full = true)
    {
        if (!full)
            Bytes({0xf3, 0x0f, 0x7e, static_cast<uint8_t>(0xc0 | (host << 3) | host)}); // MOVQ clears the upper half.
        unsigned slot = nextVector;
        for (unsigned i = 0; i < cachedVectors.size(); ++i)
            if (cachedVectors[i] == guest) {
                slot = i;
                break;
            }
        if (cachedVectors[slot] != guest) {
            if (cachedVectors[slot] != 32)
                StoreVector(cachedVectors[slot], slot + 4);
            cachedVectors[slot] = guest;
            nextVector = slot ^ 1;
        }
        Sse(0x6f, slot + 4, host);
    }

    void StoreVector(unsigned guest, unsigned host)
    {
        Bytes({0xf3});
        Rex(false, host, R11);
        Bytes({0x0f, 0x7f});
        Address(host, R11, guest * 16);
    }

    void FlushVectors()
    {
        if (cachedVectors[0] == 32 && cachedVectors[1] == 32)
            return;
        Load(R11, Bx, offsetof(Arm64BlockContext, vectors));
        for (unsigned slot = 0; slot < cachedVectors.size(); ++slot) {
            if (cachedVectors[slot] != 32)
                StoreVector(cachedVectors[slot], slot + 4);
            cachedVectors[slot] = 32;
        }
        nextVector = 0;
    }

    void SseShift(uint8_t opcode, unsigned operation, unsigned reg, unsigned count)
    {
        Bytes({0x66, 0x0f, opcode, static_cast<uint8_t>(0xc0 | (operation << 3) | reg), static_cast<uint8_t>(count)});
    }

    void Shuffle(unsigned dest, unsigned src, unsigned control)
    {
        Bytes({0x66, 0x0f, 0x70, static_cast<uint8_t>(0xc0 | (dest << 3) | src), static_cast<uint8_t>(control)});
    }

    bool VectorInstruction(uint32_t word);

    void Unary(unsigned reg, unsigned operation, bool wide)
    {
        Rex(wide, 0, reg);
        Bytes({0xf7, static_cast<uint8_t>(0xc0 | (operation << 3) | (reg & 7))});
    }

    void Shift(unsigned reg, unsigned kind, unsigned amount, bool wide, bool variable = false)
    {
        static constexpr unsigned operations[]{4, 5, 7, 1};
        if (!variable && !amount)
            return;
        Rex(wide, 0, reg);
        Bytes({static_cast<uint8_t>(variable ? 0xd3 : 0xc1),
               static_cast<uint8_t>(0xc0 | (operations[kind] << 3) | (reg & 7))});
        if (!variable)
            code.push_back(static_cast<uint8_t>(amount));
    }

    size_t Jump(unsigned condition = 16)
    {
        if (condition == 16)
            code.push_back(0xe9);
        else
            Bytes({0x0f, static_cast<uint8_t>(0x80 + condition)});
        const auto at = code.size();
        Immediate(0, 4);
        return at;
    }

    void Patch(size_t at, size_t target)
    {
        const auto displacement = static_cast<int32_t>(target - at - 4);
        std::memcpy(code.data() + at, &displacement, 4);
    }

    void Finish(uintptr_t target, Arm64BlockExit kind, uint32_t count)
    {
        PcLiteral(target);
        Store(Bx, offsetof(Arm64BlockContext, pc), Ax);
        const auto instruction = start + (count - 1) * 4;
        // These fields are usually only four bytes apart. Derive the second
        // address from the already relocated first one; distant/wrapping
        // targets retain the full independent literal.
        if (compactPc && instruction == target) {
        }
        else if (compactPc && instruction > target && instruction - target <= INT32_MAX)
            ArithmeticImmediate(Ax, static_cast<uint32_t>(instruction - target), false, true);
        else if (compactPc && target > instruction && target - instruction <= INT32_MAX)
            ArithmeticImmediate(Ax, static_cast<uint32_t>(target - instruction), true, true);
        else
            PcLiteral(instruction);
        Store(Bx, offsetof(Arm64BlockContext, instruction), Ax);
        FinishState(kind, count);
    }

    void FinishRegister(Arm64BlockExit kind, uint32_t count)
    {
        PcLiteral(start + (count - 1) * 4);
        Store(Bx, offsetof(Arm64BlockContext, instruction), Ax);
        FinishState(kind, count);
    }

    void FinishState(Arm64BlockExit kind, uint32_t count)
    {
        Field(offsetof(Arm64BlockContext, exit), static_cast<uint32_t>(kind));
        Count(count);
        exits.push_back(Jump());
        ended = true;
    }

    void Count(uint32_t count)
    {
        Load(Ax, Bx, offsetof(Arm64BlockContext, completed), false);
        ArithmeticImmediate(Ax, count, false, false);
        Store(Bx, offsetof(Arm64BlockContext, executed), Ax, false);
    }

    void Repeat(uintptr_t target, uint32_t count)
    {
        if (target != start)
            return;
        // Re-enter the same validated block only while a complete next
        // iteration fits the caller's signal and instruction budget.
        Load(Ax, Bx, offsetof(Arm64BlockContext, completed), false);
        ArithmeticImmediate(Ax, 0, false, false);
        const auto addition = code.size() - 1;
        Load(Dx, Bx, offsetof(Arm64BlockContext, budget), false);
        Binary(0x39, Ax, Dx, false);
        const auto done = Jump(7); // JA: next iteration exceeds budget.
        ArithmeticImmediate(Ax, 0, true, false);
        const auto subtraction = code.size() - 1;
        repeats.push_back({addition, subtraction, count});
        Store(Bx, offsetof(Arm64BlockContext, completed), Ax, false);
        const auto again = Jump();
        Patch(again, loopStart);
        Patch(done, code.size());
    }

    void Flags(bool subtract = false, bool logical = false)
    {
        // Capture all flags before any packing operation changes host EFLAGS.
        Bytes({0x41, 0x0f, 0x98, 0xc0, 0x41, 0x0f, 0x94, 0xc1}); // SETS r8b; SETZ r9b.
        Bytes({0x0f, static_cast<uint8_t>(subtract ? 0x93 : 0x92), 0xc2, 0x41, 0x0f, 0x90, 0xc3});
        Bytes({0x0f, 0xb6, 0xd2, 0x45, 0x0f, 0xb6, 0xc0, 0x45, 0x0f, 0xb6, 0xc9, 0x45, 0x0f, 0xb6, 0xdb});
        Bytes({0x41, 0xc1, 0xe0, 0x03, 0x41, 0xc1, 0xe1, 0x02, 0xd1, 0xe2});
        Binary(0x09, R8, R9, false);
        if (!logical) {
            Binary(0x09, R8, Dx, false);
            Binary(0x09, R8, R11, false);
        }
        Store(Bx, offsetof(Arm64BlockContext, nzcv), R8, false);
        Field(offsetof(Arm64BlockContext, flagsValid), 1);
        flagsWritten = true;
    }

    void TestCondition(unsigned condition)
    {
        if (condition < 14 && !flagsWritten)
            requiresFlags = true;
        uint32_t mask = 0;
        for (unsigned flags = 0; flags < 16; ++flags)
            if (Condition(condition, flags))
                mask |= 1u << flags;
        Literal(R8, mask, false);
        Load(R9, Bx, offsetof(Arm64BlockContext, nzcv), false);
        Bytes({0x45, 0x0f, 0xa3, 0xc8}); // BT r8d,r9d; CF is the condition result.
    }

    void Conditional(size_t jumpToTaken, uintptr_t target, uint32_t count)
    {
        // Keep the untaken path in native code; a taken branch exits with the
        // exact prefix count. Repeating paths reserve the longest continuation.
        const auto continued = Jump();
        Patch(jumpToTaken, code.size());
        Repeat(target, count);
        Finish(target, Arm64BlockExit::Branch, count);
        Patch(continued, code.size());
        ended = false;
        terminates = true;
    }

    void Memory(uint32_t word, uintptr_t pc, uint32_t count, Arm64BlockMemory kind, bool store)
    {
        needsMemory = true;
        const bool scalar = kind == Arm64BlockMemory::ScalarLoad4 || kind == Arm64BlockMemory::ScalarLoad8 ||
                            kind == Arm64BlockMemory::ScalarStore4 || kind == Arm64BlockMemory::ScalarStore8;
        if (scalar) {
            Read(Ax, (word >> 5) & 31, 64, true);
            if (word & 0x01000000)
                ArithmeticImmediate(Ax, ((word >> 10) & 4095) << (word >> 30), false, true);
            else {
                const auto option = (word >> 13) & 7;
                Read(Dx, (word >> 16) & 31, option & 1 ? 64 : 32);
                if (option == 6) {
                    Shift(Dx, 0, 32, true);
                    Shift(Dx, 2, 32, true);
                }
                if (word & 0x1000)
                    Shift(Dx, 0, word >> 30, true);
                Binary(0x01, Ax, Dx, true);
            }
            Store(Bx, offsetof(Arm64BlockContext, transferAddress), Ax);
            if (store) {
                Read(Ax, word & 31, word >> 30 == 3 ? 64 : 32);
                Store(Bx, offsetof(Arm64BlockContext, transferValue), Ax);
            }
        }
        const bool stackTrace = store && !immutable && stackStoreTrace;
        if (stackTrace)
            Field(offsetof(Arm64BlockContext, stackStoreOnly), 0);
        PcLiteral(pc);
        Store(Bx, offsetof(Arm64BlockContext, instruction), Ax);
        if (compactPc)
            ArithmeticImmediate(Ax, 4, false, true);
        else
            PcLiteral(pc + 4);
        Store(Bx, offsetof(Arm64BlockContext, pc), Ax);
        Count(count);
        Move(Cx, Bx);
        Literal(Dx, word, false);
        Literal(R8, static_cast<uint32_t>(kind), false);
        code.push_back(0xff);
        Address(2, Bx, offsetof(Arm64BlockContext, memory));
        code.push_back(0x83);
        Address(7, Bx, offsetof(Arm64BlockContext, exit));
        code.push_back(static_cast<uint8_t>(Arm64BlockExit::Failure));
        exits.push_back(Jump(4)); // JE epilogue on captured failure.
        Reload();
        if (scalar && !store) {
            Load(Ax, Bx, offsetof(Arm64BlockContext, transferValue));
            Write(word & 31, Ax);
        }
        // ELF executable pages cannot be made writable by the guest. Mapped
        // code can have a writable alias. Only an explicit certificate for
        // writes to the owner's non-executable stack permits continuation.
        if (store && !immutable) {
            size_t safe = 0;
            if (stackTrace) {
                code.push_back(0x83);
                Address(7, Bx, offsetof(Arm64BlockContext, stackStoreOnly));
                code.push_back(1);
                safe = Jump(4); // JE: only verified stack writes may continue.
            }
            Finish(pc + 4, Arm64BlockExit::Continue, count);
            if (stackTrace) {
                Patch(safe, code.size());
                ended = false;
            }
        }
    }

    static uint64_t LogicalMask(uint32_t word, unsigned width)
    {
        const unsigned n = (word >> 22) & 1, r = (word >> 16) & 63, s = (word >> 10) & 63;
        const unsigned length = std::bit_width((n << 6) | (s ^ 63));
        if (length < 2 || (n && width == 32))
            return 0;
        const unsigned size = 1u << (length - 1), levels = size - 1, ones = (s & levels) + 1, rotation = r & levels;
        if (ones == size)
            return 0;
        const auto element = (uint64_t{1} << ones) - 1, mask = UINT64_MAX >> (64 - size);
        const auto value = ((element >> rotation) | (element << ((size - rotation) & levels))) & mask;
        uint64_t result = 0;
        for (unsigned bit = 0; bit < width; bit += size)
            result |= value << bit;
        return result;
    }

    bool Instruction(uint32_t word, uintptr_t pc, uint32_t count);
    uintptr_t start, bias;
    std::span<const uint8_t> source;
    std::vector<size_t> exits;
    std::vector<std::array<size_t, 3>> repeats;
    bool flagsWritten = false, ended = false;
    std::array<unsigned, 2> cachedVectors{32, 32}; // XMM4 and XMM5 are volatile in the Windows x64 ABI.
    unsigned nextVector = 0;
    const bool immutable;
    const bool compactPc, persistent, stackStoreTrace, scalarTransfers;
    size_t loopStart = 0;
};

bool Compiler::Instruction(uint32_t word, uintptr_t pc, uint32_t count)
{
    const unsigned dest = word & 31, src = (word >> 5) & 31, right = (word >> 16) & 31, width = word >> 31 ? 64 : 32;
    const bool wide = width == 64;
    if (word == 0xd503201f || word == 0xd503241f || word == 0xd503245f || word == 0xd503249f || word == 0xd50324df ||
        word == 0xd503233f || word == 0xd50323bf || word == 0xd50320ff || word == 0xd503219f || word == 0xd50321df)
        return true;
    if ((word & 0xfffffc1f) == 0xd65f0000 || (word & 0xffdffc1f) == 0xd61f0000) {
        Read(Ax, src, 64);
        Store(Bx, offsetof(Arm64BlockContext, pc), Ax);
        if ((word & 0xfffffc1f) != 0xd65f0000 && (word & 0x00200000)) {
            PcLiteral(pc + 4);
            Write(30, Ax);
        }
        FinishRegister((word & 0xfffffc1f) == 0xd65f0000 ? Arm64BlockExit::Return : Arm64BlockExit::Branch, count);
        return true;
    }
    if ((word & 0x7c000000) == 0x14000000) {
        if (word >> 31) {
            PcLiteral(pc + 4);
            Write(30, Ax);
        }
        const auto target = pc + Signed(word & 0x03ffffff, 26) * 4;
        Repeat(target, count);
        Finish(target, Arm64BlockExit::Branch, count);
        return true;
    }
    if ((word & 0xff000010) == 0x54000000) {
        TestCondition(word & 15);
        const auto taken = Jump(2);
        Conditional(taken, pc + Signed((word >> 5) & 0x7ffff, 19) * 4, count);
        return true;
    }
    if ((word & 0x7e000000) == 0x34000000 || (word & 0x7e000000) == 0x36000000) {
        Read(Ax, dest, width);
        if ((word & 0x7e000000) == 0x34000000)
            Binary(0x85, Ax, Ax, wide);
        else {
            const unsigned bit = ((word >> 26) & 32) | ((word >> 19) & 31);
            Rex(wide, 0, Ax);
            Bytes({0x0f, 0xba, 0xe0, static_cast<uint8_t>(bit)}); // BT rax,imm8.
        }
        const bool testBit = (word & 0x7e000000) == 0x36000000;
        const auto taken = Jump(testBit ? (word & 0x01000000 ? 2 : 3) : (word & 0x01000000 ? 5 : 4));
        Conditional(taken, pc + Signed((word >> 5) & (testBit ? 0x3fff : 0x7ffff), testBit ? 14 : 19) * 4, count);
        return true;
    }
    if ((word & 0x1f000000) == 0x10000000) {
        const auto delta = Signed((((word >> 5) & 0x7ffff) << 2) | ((word >> 29) & 3), 21);
        PcLiteral(word >> 31 ? bias + ((pc - bias) & ~uint64_t{4095}) + delta * 4096 : pc + delta);
        Write(dest, Ax);
        return true;
    }
    if ((word & 0x1f800000) == 0x12800000) {
        const unsigned kind = (word >> 29) & 3, shift = ((word >> 21) & 3) * 16;
        if (kind == 1 || shift >= width)
            return false;
        const auto value = uint64_t((word >> 5) & 65535) << shift;
        if (kind == 3) {
            Read(Ax, dest, width);
            Literal(Dx, ~(uint64_t{65535} << shift), wide);
            Binary(0x21, Ax, Dx, wide);
            Literal(Dx, value, wide);
            Binary(0x09, Ax, Dx, wide);
        }
        else
            Literal(Ax, kind == 0 ? ~value : value, wide);
        Write(dest, Ax);
        return true;
    }
    const bool immediate = (word & 0x1f800000) == 0x11000000, shifted = (word & 0x1f200000) == 0x0b000000;
    const bool extended = (word & 0x1f200000) == 0x0b200000;
    if (immediate || shifted || extended) {
        const unsigned extension = (word >> 13) & 7, bits = 8u << (extension & 3), amount = (word >> 10) & 7;
        if (extended && ((word & 0x00c00000) || bits > width || amount > 4))
            return false;
        if ((immediate || extended) && dest == 31 && !(word & 0x20000000)) {
            if (!wide)
                return false;
            Memory(word, pc, count, Arm64BlockMemory::StackArithmetic, false);
            return true;
        }
        if (shifted && (((word >> 22) & 3) == 3 || ((word >> 10) & 63) >= width))
            return false;
        Read(Ax, src, width, immediate || extended);
        if (immediate)
            ArithmeticImmediate(Ax, ((word >> 10) & 4095) << ((word & 0x00400000) ? 12 : 0), word & 0x40000000, wide);
        else {
            Read(Dx, right, width);
            if (extended) {
                Shift(Dx, 0, width - bits, wide);
                Shift(Dx, extension & 4 ? 2 : 1, width - bits, wide);
                Shift(Dx, 0, amount, wide);
            }
            else
                Shift(Dx, (word >> 22) & 3, (word >> 10) & 63, wide);
            Binary(word & 0x40000000 ? 0x29 : 0x01, Ax, Dx, wide);
        }
        Write(dest, Ax);
        if (word & 0x20000000)
            Flags(word & 0x40000000);
        return true;
    }
    const bool logicalImmediate = (word & 0x1f800000) == 0x12000000;
    if (logicalImmediate || (word & 0x1f000000) == 0x0a000000) {
        const unsigned operation = (word >> 29) & 3;
        const auto mask = logicalImmediate ? LogicalMask(word, width) : 0;
        if ((logicalImmediate && !mask) || (!logicalImmediate && ((word >> 10) & 63) >= width))
            return false;
        if (logicalImmediate && dest == 31 && operation != 3) {
            Memory(word, pc, count, Arm64BlockMemory::StackArithmetic, false);
            return true;
        }
        Read(Ax, src, width);
        if (logicalImmediate)
            Literal(Dx, mask, wide);
        else {
            Read(Dx, right, width);
            Shift(Dx, (word >> 22) & 3, (word >> 10) & 63, wide);
            if (word & 0x00200000)
                Unary(Dx, 2, wide);
        }
        static constexpr uint8_t opcodes[]{0x21, 0x09, 0x31, 0x21};
        Binary(opcodes[operation], Ax, Dx, wide);
        Write(dest, Ax);
        if (operation == 3)
            Flags(false, true);
        return true;
    }
    if ((word & 0x7fe0f000) == 0x1ac02000) {
        Read(Ax, src, width);
        Read(Cx, right, 64);
        Shift(Ax, (word >> 10) & 3, 0, wide, true);
        Write(dest, Ax);
        return true;
    }
    if ((word & 0x7fe00000) == 0x1b000000) { // MADD/MSUB, including MUL/MNEG aliases.
        Read(Ax, src, width);
        Read(Dx, right, width);
        Read(Cx, (word >> 10) & 31, width);
        Rex(wide, Ax, Dx);
        Bytes({0x0f, 0xaf, 0xc2}); // IMUL eax/rax,edx/rdx; only the low product is required.
        if (word & 0x8000) {
            Binary(0x29, Cx, Ax, wide);
            Move(Ax, Cx, wide);
        }
        else
            Binary(0x01, Ax, Cx, wide);
        Write(dest, Ax);
        return true;
    }
    if ((word & 0x1f800000) == 0x13000000 && ((word >> 29) & 3) != 3) {
        const unsigned kind = (word >> 29) & 3, r = (word >> 16) & 63, s = (word >> 10) & 63;
        if (((word >> 22) & 1) != wide || r >= width || s >= width)
            return false;
        // Keep the frequent full-width shift aliases compact.
        if (kind == 2 && s == width - 1) {
            Read(Ax, src, width);
            Shift(Ax, 1, r, wide);
            Write(dest, Ax);
            return true;
        }
        if (kind == 0 && s == width - 1) {
            Read(Ax, src, width);
            Shift(Ax, 2, r, wide);
            Write(dest, Ax);
            return true;
        }
        const unsigned position = r > s ? width - r : 0, bits = s + 1 - (position ? 0 : r);
        const auto mask = (UINT64_MAX >> (64 - bits)) << position;
        Read(Ax, src, width);
        Shift(Ax, position ? 0 : 1, position ? position : r, wide);
        Literal(Dx, mask, wide);
        Binary(0x21, Ax, Dx, wide);
        if (kind == 0) {
            Shift(Ax, 0, width - position - bits, wide);
            Shift(Ax, 2, width - position - bits, wide);
        }
        else if (kind == 1) {
            Read(Dx, dest, width);
            Literal(R8, ~mask, wide);
            Binary(0x21, Dx, R8, wide);
            Binary(0x09, Ax, Dx, wide);
        }
        Write(dest, Ax);
        return true;
    }
    if ((word & 0x3fe00800) == 0x1a800000) {
        Read(Ax, src, width);
        Read(Dx, right, width);
        if (word & 0x40000000)
            Unary(Dx, 2, wide);
        if (word & 0x00000400) {
            Literal(R8, 1, false);
            Binary(0x01, Dx, R8, wide);
        }
        TestCondition((word >> 12) & 15);
        Rex(wide, Ax, Dx);
        Bytes({0x0f, 0x43, 0xc2});
        Write(dest, Ax);
        return true;
    }
    if ((word & 0x3b000000) == 0x18000000) {
        if ((word & 0x04000000) && word >> 30 == 3)
            return false;
        Memory(word, pc, count, Arm64BlockMemory::Literal, false);
        return true;
    }
    // Single-register LD1/ST1 lane transfers retain the interpreter's guarded
    // access, lane preservation and post-index semantics inside native loops.
    if ((word & 0xbf202000u) == 0x0d000000u) {
        const unsigned kind = (word >> 13) & 6, size = (word >> 10) & 3, s = (word >> 12) & 1;
        const bool load = word & 0x00400000u;
        if ((!(word & 0x00800000u) && ((word >> 16) & 31)) || kind == 2 && (size & 1) ||
            kind == 4 && !(size == 0 || size == 1 && !s) || kind == 6 && (!load || s))
            return false;
        needsVectors = true;
        Memory(word, pc, count, Arm64BlockMemory::VectorLane, !load);
        return true;
    }
    if ((word & 0x3b000000) == 0x39000000 || (word & 0x3b200000) == 0x38000000 || (word & 0x3b200c00) == 0x38200800) {
        const bool vector = word & 0x04000000;
        const auto op = (word >> 22) & 3;
        if (!vector && word >> 30 == 3 && (word & 0x00800000))
            return true;
        if (!vector && word >> 30 == 2 && op == 3)
            return false;
        if (scalarTransfers && !vector && word >> 30 >= 2 && op <= 1 &&
            ((word & 0x01000000) || ((word & 0x3b200c00) == 0x38200800 && (word & 0x4000)))) {
            const auto kind = op ? (word >> 30 == 3 ? Arm64BlockMemory::ScalarLoad8 : Arm64BlockMemory::ScalarLoad4)
                                 : (word >> 30 == 3 ? Arm64BlockMemory::ScalarStore8 : Arm64BlockMemory::ScalarStore4);
            Memory(word, pc, count, kind, !op);
            return true;
        }
        Memory(word, pc, count, Arm64BlockMemory::Transfer, vector ? !(op & 1) : !op);
        return true;
    }
    const auto pair = word & 0xfe000000;
    if (pair == 0x28000000 || (word & 0xfe400000) == 0x68400000 || pair == 0xa8000000 || pair == 0x2c000000 ||
        pair == 0x6c000000 || pair == 0xac000000) {
        const auto kind = pair == 0xa8000000                           ? Arm64BlockMemory::Pair8
                          : pair == 0xac000000                         ? Arm64BlockMemory::Pair16Vector
                          : (pair == 0x2c000000 || pair == 0x6c000000) ? Arm64BlockMemory::Pair4Vector
                                                                       : Arm64BlockMemory::Pair4;
        // 64-bit vector pairs transfer eight bytes, represented by a distinct callback tag below.
        if (pair == 0x6c000000)
            return false;
        Memory(word, pc, count, kind, !(word & 0x00400000));
        return true;
    }
    return false;
}

bool Compiler::VectorInstruction(uint32_t word)
{
    const auto move = word & 0xfffffc00u;
    const bool highLane = move == 0x9eae0000 || move == 0x9eaf0000;
    const bool toInteger = move == 0x9e660000 || move == 0x1e260000 || move == 0x9eae0000;
    const bool fromInteger = move == 0x9e670000 || move == 0x1e270000 || move == 0x9eaf0000;
    const bool scalarMove = (word & 0xffbffc00u) == 0x1e204000;
    const auto alu = word & 0xbf20fc00u, pair = word & 0x9f3ffc00u, widen = alu & ~0x20000000u;
    const unsigned size = (word >> 22) & 3, dest = word & 31, left = (word >> 5) & 31, right = (word >> 16) & 31;
    const bool full = word & 0x40000000u;
    const bool add = alu == 0x0e208400 || alu == 0x2e208400;
    const bool longPair = (word & 0x20000000u) && (pair == 0x0e202800 || pair == 0x0e206800);
    const bool longAdd = (widen & ~0x3000u) == 0x0e200000;
    const bool countBits = (word & 0xbffffc00u) == 0x0e205800;
    const bool sumLong = (word & 0xbf3ffc00u) == 0x2e303800;
    const bool horizontalSum = (word & 0xbf3ffc00u) == 0x0e31b800;
    const bool compareUnsigned = alu == 0x2e203400 && size < 3;
    const bool duplicate = (word & 0xbfe0fc00u) == 0x0e000c00;
    const unsigned duplicateSize = std::countr_zero((word >> 16) & 31);
    const auto indexed = word & 0xbf00f400u;
    const bool wordProduct = size == 1 && (indexed == 0x0f008000 || indexed == 0x2f000000 || indexed == 0x2f004000);
    const auto indexedLong = word & 0x9f00f400u;
    const auto longProduct = word & 0x9f20fc00u;
    const bool indexedWiden = indexedLong == 0x0f002000 || indexedLong == 0x0f006000 || indexedLong == 0x0f00a000;
    const bool wideningProduct =
        (size <= 1 && (longProduct == 0x0e208000 || longProduct == 0x0e20a000 || longProduct == 0x0e20c000)) ||
        (size == 1 && indexedWiden);
    const unsigned extractOffset = (word >> 11) & 15;
    const bool extract = (word & 0xbfe08400u) == 0x2e000000 && (full || extractOffset < 8);
    const auto bitwise = word & 0xbfe0fc00u;
    const bool logic = bitwise == 0x0e201c00 || bitwise == 0x0ea01c00 || bitwise == 0x2e201c00;
    const auto signedAlu = alu & ~0x20000000u;
    const bool halving = size == 1 && (signedAlu == 0x0e200400 || signedAlu == 0x0e201400 || signedAlu == 0x0e202400);
    const bool byteAverage = size == 0 && alu == 0x2e201400;
    const bool minmax = (size == 1 && !(word & 0x20000000u) || size == 0 && (word & 0x20000000u)) &&
                        (signedAlu == 0x0e206400 || signedAlu == 0x0e206c00);
    const bool multiply = size == 1 && (alu == 0x0e209c00 || signedAlu == 0x0e209400);
    const unsigned immediateBits = (word >> 16) & 127, shiftWidth = std::bit_floor(immediateBits);
    const auto shiftKind = word & 0xbf80fc00u;
    const bool shiftLeft = shiftKind == 0x0f005400 && shiftWidth >= 16;
    const bool shiftRight =
        (shiftKind & ~0x20003000u) == 0x0f000400 && shiftWidth >= 16 && ((word & 0x20000000u) || shiftWidth < 64);
    if (duplicate) {
        if (duplicateSize > 3 || (duplicateSize == 3 && !full))
            return false;
        needsVectors = true;
        Load(R11, Bx, offsetof(Arm64BlockContext, vectors));
        Read(Ax, left, duplicateSize == 3 ? 64 : 32);
        Bytes({0x66});
        Rex(duplicateSize == 3, 0, Ax);
        Bytes({0x0f, 0x6e, 0xc0}); // MOVD/MOVQ xmm0,eax/rax.
        if (duplicateSize == 3)
            Sse(0x6c, 0, 0);
        else {
            if (!duplicateSize)
                Sse(0x60, 0, 0); // Duplicate the low byte into the low halfword.
            if (duplicateSize < 2)
                Bytes({0xf2, 0x0f, 0x70, 0xc0, 0}); // PSHUFLW broadcasts the low halfword.
            Shuffle(0, 0, 0);
        }
        VectorWrite(dest, 0, full);
        return true;
    }
    if (toInteger || fromInteger || scalarMove) {
        FlushVectors();
        needsVectors = true;
        Load(R11, Bx, offsetof(Arm64BlockContext, vectors));
        const bool wide = scalarMove ? word & 0x00400000u : word & 0x80000000u;
        if (fromInteger)
            Read(Ax, left, wide ? 64 : 32);
        else
            Load(Ax, R11, left * 16 + (highLane ? 8 : 0), wide);
        if (toInteger)
            Write(dest, Ax);
        else if (highLane)
            Store(R11, dest * 16 + 8, Ax);
        else {
            Store(R11, dest * 16, Ax);
            Literal(Ax, 0);
            Store(R11, dest * 16 + 8, Ax);
        }
        return true;
    }
    if (!add && !longPair && !longAdd && !countBits && !sumLong && !wordProduct && !extract && !logic && !halving &&
        !minmax && !multiply && !shiftLeft && !shiftRight && !wideningProduct && !byteAverage && !horizontalSum &&
        !compareUnsigned)
        return false;
    if ((add && size == 3 && !full) || ((longPair || longAdd || sumLong) && size == 3) ||
        (sumLong && size == 2 && !full) || (horizontalSum && (size == 3 || (size == 2 && !full))) ||
        ((shiftLeft || shiftRight) && shiftWidth == 64 && !full))
        return false;
    needsVectors = true;
    Load(R11, Bx, offsetof(Arm64BlockContext, vectors));
    VectorRead(0, left);
    static constexpr uint8_t sums[]{0xfc, 0xfd, 0xfe, 0xd4}, differences[]{0xf8, 0xf9, 0xfa, 0xfb};
    static constexpr uint8_t unpack[]{0x60, 0x61, 0x62};
    if (compareUnsigned) {
        VectorRead(1, right);
        static constexpr uint64_t signs[]{0x8080808080808080ull, 0x8000800080008000ull, 0x8000000080000000ull};
        Literal(Ax, signs[size]);
        Bytes({0x66, 0x48, 0x0f, 0x6e, 0xd0}); // MOVQ xmm2,rax.
        Sse(0x6c, 2, 2);
        Sse(0xef, 0, 2);
        Sse(0xef, 1, 2);
        Sse(static_cast<uint8_t>(0x64 + size), 0, 1); // Signed comparison after flipping each unsigned sign bit.
        VectorWrite(dest, 0, full);
        return true;
    }
    if (horizontalSum) {
        if (!full)
            Bytes({0xf3, 0x0f, 0x7e, 0xc0}); // Ignore inactive upper source lanes.
        for (unsigned distance = full ? 8 : 4; distance >= (1u << size); distance /= 2) {
            Sse(0x6f, 1, 0);
            SseShift(0x73, 3, 1, distance);
            Sse(sums[size], 0, 1);
        }
        const unsigned clear = 16 - (1u << size);
        SseShift(0x73, 7, 0, clear);
        SseShift(0x73, 3, 0, clear); // A scalar ADDV result clears every other destination bit.
        VectorWrite(dest, 0);
        return true;
    }
    if (wideningProduct) {
        if (indexedWiden) {
            const bool upper = word & (1u << 11);
            const auto index = (word >> 20) & 3;
            VectorRead(1, right & 15);
            Bytes({static_cast<uint8_t>(upper ? 0xf3 : 0xf2), 0x0f, 0x70, 0xc9, static_cast<uint8_t>(index * 0x55)});
            Shuffle(1, 1, upper ? 0xaa : 0);
        }
        else {
            VectorRead(1, right);
            if (full)
                SseShift(0x73, 3, 1, 8);
        }
        if (full)
            SseShift(0x73, 3, 0, 8);
        if (!size) {
            for (uint8_t operand : {uint8_t{0}, uint8_t{1}}) {
                Sse(0xef, 2, 2);
                if (!(word & 0x20000000u))
                    Sse(0x64, 2, operand); // PCMPGTB against zero produces each byte's sign extension.
                Sse(0x60, operand, 2);
            }
            Sse(0xd5, 0, 1); // Eight exact signed or unsigned byte products in halfwords.
        }
        else {
            Sse(0x6f, 2, 0);
            Sse(0xd5, 0, 1);                             // Low product words.
            Sse(word & 0x20000000u ? 0xe4 : 0xe5, 2, 1); // Unsigned or signed high product words.
            Sse(0x61, 0, 2);                             // Reassemble four exact 32-bit products.
        }
        const bool accumulate = indexedWiden ? indexedLong != 0x0f00a000 : longProduct != 0x0e20c000;
        const bool subtract = indexedWiden ? indexedLong == 0x0f006000 : longProduct == 0x0e20a000;
        if (accumulate) {
            VectorRead(1, dest);
            if (subtract) {
                Sse(differences[size + 1], 1, 0);
                Sse(0x6f, 0, 1);
            }
            else
                Sse(sums[size + 1], 0, 1);
        }
        VectorWrite(dest, 0);
        return true;
    }
    if (shiftLeft || shiftRight) {
        const auto group = static_cast<uint8_t>(0x70 + std::countr_zero(shiftWidth) - 3);
        const auto width = shiftWidth;
        if (shiftLeft)
            SseShift(group, 6, 0, immediateBits - width);
        else {
            const unsigned distance = 2 * width - immediateBits;
            if (word & 0x2000u) {
                Sse(0x6f, 1, 0);
                SseShift(group, 2, 1, distance - 1);
                SseShift(group, 6, 1, width - 1);
                SseShift(group, 2, 1, width - 1);
            }
            SseShift(group, word & 0x20000000u ? 2 : 4, 0, distance);
            const auto sum = sums[std::countr_zero(width) - 3];
            if (word & 0x2000u)
                Sse(sum, 0, 1);
            if (word & 0x1000u) {
                VectorRead(1, dest);
                Sse(sum, 0, 1);
            }
        }
        VectorWrite(dest, 0, full);
        return true;
    }
    if (byteAverage) {
        VectorRead(1, right);
        Sse(0xe0, 0, 1); // PAVGB: exact unsigned rounding halving addition.
        VectorWrite(dest, 0, full);
        return true;
    }
    if (halving) {
        VectorRead(1, right);
        const unsigned rightShift = word & 0x20000000u ? 2 : 4;
        Sse(0x6f, 2, 0);
        if (signedAlu == 0x0e202400) {
            Sse(0xdf, 2, 1); // The borrowed low bit of (~a & b) corrects the halved difference.
            SseShift(0x71, 6, 2, 15);
            SseShift(0x71, 2, 2, 15);
            SseShift(0x71, rightShift, 0, 1);
            SseShift(0x71, rightShift, 1, 1);
            Sse(0xf9, 0, 1);
            Sse(0xf9, 0, 2);
        }
        else {
            Sse(0xef, 2, 1);
            Sse(0xdb, 0, 1);
            if (word & 0x1000u) {
                Sse(0x6f, 3, 2);
                SseShift(0x71, 6, 3, 15);
                SseShift(0x71, 2, 3, 15);
            }
            SseShift(0x71, rightShift, 2, 1);
            Sse(0xfd, 0, 2);
            if (word & 0x1000u)
                Sse(0xfd, 0, 3);
        }
        VectorWrite(dest, 0, full);
        return true;
    }
    if (minmax) {
        VectorRead(1, right);
        const bool minimum = word & 0x800;
        Sse(size ? (minimum ? 0xea : 0xee) : (minimum ? 0xda : 0xde), 0, 1);
        VectorWrite(dest, 0, full);
        return true;
    }
    if (multiply) {
        VectorRead(1, right);
        Sse(0xd5, 0, 1);
        if (signedAlu == 0x0e209400) {
            VectorRead(1, dest);
            if (word & 0x20000000u) {
                Sse(0xf9, 1, 0);
                Sse(0x6f, 0, 1);
            }
            else
                Sse(0xfd, 0, 1);
        }
        VectorWrite(dest, 0, full);
        return true;
    }
    if (logic) {
        VectorRead(1, right);
        Sse(bitwise == 0x0e201c00 ? 0xdb : bitwise == 0x0ea01c00 ? 0xeb : 0xef, 0, 1); // PAND, POR or PXOR.
        VectorWrite(dest, 0, full);
        return true;
    }
    if (extract) {
        if (extractOffset) {
            VectorRead(1, right);
            if (!full)
                Sse(0x6c, 0, 1); // Concatenate the low 64 bits of each source.
            SseShift(0x73, 3, 0, extractOffset);
            if (full) {
                SseShift(0x73, 7, 1, 16 - extractOffset);
                Sse(0xeb, 0, 1);
            }
        }
        VectorWrite(dest, 0, full);
        return true;
    }
    if (wordProduct) {
        // PSHUFLW/PSHUFHW broadcasts within a half; PSHUFD repeats that word pair across the vector.
        const bool upper = word & (1u << 11);
        const auto index = (word >> 20) & 3;
        VectorRead(1, right & 15);
        Bytes({static_cast<uint8_t>(upper ? 0xf3 : 0xf2), 0x0f, 0x70, 0xc9, static_cast<uint8_t>(index * 0x55)});
        Shuffle(1, 1, upper ? 0xaa : 0);
        Sse(0xd5, 0, 1); // PMULLW
        if (indexed == 0x0f008000)
            VectorWrite(dest, 0, full);
        else {
            VectorRead(1, dest);
            Sse(indexed == 0x2f004000 ? 0xf9 : 0xfd, 1, 0); // PSUBW or PADDW
            VectorWrite(dest, 1, full);
        }
        return true;
    }
    if (countBits) {
        const auto mask = [&](uint64_t value) {
            Literal(Ax, value);
            Bytes({0x66, 0x48, 0x0f, 0x6e, 0xd0}); // MOVQ xmm2,rax.
            Sse(0x6c, 2, 2);
        };
        Sse(0x6f, 1, 0);
        SseShift(0x71, 2, 1, 1);
        mask(0x5555555555555555ull);
        Sse(0xdb, 1, 2);
        Sse(0xf8, 0, 1);
        Sse(0x6f, 1, 0);
        SseShift(0x71, 2, 1, 2);
        mask(0x3333333333333333ull);
        Sse(0xdb, 0, 2);
        Sse(0xdb, 1, 2);
        Sse(0xfc, 0, 1);
        Sse(0x6f, 1, 0);
        SseShift(0x71, 2, 1, 4);
        Sse(0xfc, 0, 1);
        mask(0x0f0f0f0f0f0f0f0full);
        Sse(0xdb, 0, 2);
        VectorWrite(dest, 0, full);
        return true;
    }
    if (sumLong) {
        Sse(0xef, 2, 2);
        if (!size) {
            if (!full)
                Bytes({0xf3, 0x0f, 0x7e, 0xc0}); // MOVQ ignores the upper eight source bytes.
            Sse(0xf6, 0, 2);                     // PSADBW against zero sums unsigned bytes into qwords.
        }
        else {
            Sse(0x6f, 1, 0);
            Sse(unpack[size], 0, 2);
            if (full) {
                Sse(size == 1 ? 0x69 : 0x6a, 1, 2);
                Sse(sums[size + 1], 0, 1);
            }
        }
        Shuffle(1, 0, 0x4e);
        Sse(size == 1 ? 0xfe : 0xd4, 0, 1);
        if (size == 1) {
            Shuffle(1, 0, 0xb1);
            Sse(0xfe, 0, 1);
            SseShift(0x73, 7, 0, 12);
            SseShift(0x73, 3, 0, 12);
        }
        VectorWrite(dest, 0, false);
        return true;
    }
    if (add) {
        VectorRead(1, right);
        Sse(alu == 0x0e208400 ? sums[size] : differences[size], 0, 1);
        VectorWrite(dest, 0, full);
        return true;
    }
    if (longAdd) {
        VectorRead(1, right);
        Sse(0xef, 2, 2);
        if (full)
            SseShift(0x73, 3, 1, 8); // PSRLDQ selects the high narrow half.
        if (!(word & 0x20000000u))
            Sse(static_cast<uint8_t>(0x64 + size), 2, 1);
        Sse(unpack[size], 1, 2);
        if (!(widen & 0x1000)) {
            if (full)
                SseShift(0x73, 3, 0, 8);
            if (!(word & 0x20000000u)) {
                Sse(0xef, 2, 2);
                Sse(static_cast<uint8_t>(0x64 + size), 2, 0);
            }
            Sse(unpack[size], 0, 2);
        }
        Sse((widen & 0x2000) ? differences[size + 1] : sums[size + 1], 0, 1);
        VectorWrite(dest, 0);
        return true;
    }
    if (size < 2) {
        Sse(0x75, 3, 3);
        SseShift(0x71, 2, 3, 15); // Eight signed 16-bit ones.
        if (!size) {
            Sse(0x6f, 1, 0);
            Sse(0xef, 2, 2);
            Sse(0x60, 0, 2);
            Sse(0x68, 1, 2);
            Sse(0xf5, 0, 3);
            Sse(0xf5, 1, 3);
            Sse(0x6b, 0, 1); // Byte-pair sums fit signed words (0..510).
        }
        else {
            // PMADDWD is signed; each negative input word needs +65536.
            Sse(0xef, 2, 2);
            Sse(0x65, 2, 0);
            Sse(0xf5, 2, 3);
            SseShift(0x72, 6, 2, 16);
            Sse(0xf5, 0, 3);
            Sse(0xfa, 0, 2);
        }
    }
    else {
        Sse(0x6f, 1, 0);
        Sse(0xef, 2, 2);
        Sse(0x62, 0, 2);
        Sse(0x6a, 1, 2);
        Shuffle(2, 0, 0x4e);
        Sse(0xd4, 0, 2);
        Shuffle(2, 1, 0x4e);
        Sse(0xd4, 1, 2);
        Sse(0x6c, 0, 1);
    }
    if (pair == 0x0e206800) {
        VectorRead(1, dest);
        Sse(sums[size + 1], 0, 1);
    }
    VectorWrite(dest, 0, full);
    return true;
}

}

bool Arm64BlockCompilation::Supported(uint32_t minimumInstructions) const
{
    return minimumInstructions && minimumInstructions <= Arm64MaximumBlockInstructions &&
           (words.size() >= 2 || (terminates && !words.empty())) && (words.size() >= minimumInstructions || hasLoop);
}

Arm64BlockCompilation CompileArm64Block(uintptr_t pc, uintptr_t bias, std::span<const uint8_t> source,
                                        Arm64BlockCompileOptions options)
{
    if ((pc & 3) || source.size() < 4 || (options.relocatable && !options.immutable))
        throw std::invalid_argument("invalid ARM64 block compilation input");
    Compiler compiler(pc, bias, source.first(std::min(source.size(), Arm64MaximumBlockInstructions * 4)), options);
    compiler.Build();
    compiler.relocatable = options.relocatable;
    return std::move(static_cast<Arm64BlockCompilation&>(compiler));
}

Arm64BlockArtifact MakeArm64BlockArtifact(const Arm64BlockCompilation& compiled, uintptr_t bias)
{
    if (!compiled.relocatable)
        throw std::invalid_argument("ARM64 block has no persistent relocation metadata");
    Arm64BlockArtifact artifact;
    artifact.instructions = static_cast<uint32_t>(compiled.words.size());
    artifact.flags = (compiled.requiresFlags ? 1u : 0u) | (compiled.needsMemory ? 2u : 0u) |
                     (compiled.needsVectors ? 4u : 0u) | (compiled.hasLoop ? 8u : 0u);
    artifact.source.resize(compiled.words.size() * 4);
    std::memcpy(artifact.source.data(), compiled.words.data(), artifact.source.size());
    artifact.code = compiled.code;
    artifact.relocations = compiled.relocations;
    for (auto offset : artifact.relocations) {
        if (offset > artifact.code.size() || artifact.code.size() - offset < 8)
            throw std::invalid_argument("invalid ARM64 block relocation");
        uint64_t value;
        std::memcpy(&value, artifact.code.data() + offset, 8);
        value -= bias;
        std::memcpy(artifact.code.data() + offset, &value, 8);
    }
    return artifact;
}

} // namespace stone::windows
