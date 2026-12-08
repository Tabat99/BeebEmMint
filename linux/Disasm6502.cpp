// SPDX-License-Identifier: GPL-2.0-or-later
// Uses CPU-specific opcode tables to format 6502-family instructions for the debugger.

#include "Disasm6502.h"

#include <cstdio>

// Use the debugger's CPU variant to interpret opcodes shared by different 6502-family chips.
namespace {
enum AddressMode { IMP, IMM, ABS, ZPG, ACC, INX, INY, ZPX, ABX, ABY, REL, IND, ZPY, ZPR, ILL };
struct InstInfo {
    const char* mnemonic;
    int size;
    AddressMode mode;
};

#include "OpcodeTable6502.inc"
#include "OpcodeTable65SC12.inc"
#include "OpcodeTable65C02.inc"

// Look up the opcode in the table for the selected processor.
const InstInfo& Decode(unsigned char opcode, DebuggerCpu cpu)
{
    switch (cpu) {
    case DebuggerCpu::CMOS65SC12: return optable_65sc12[opcode];
    case DebuggerCpu::CMOS65C02: return optable_65c02[opcode];
    default: return optable_6502[opcode];
    }
}
}

// Return the instruction length for an opcode on the selected CPU.
int InstructionSize6502(unsigned char opcode, DebuggerCpu cpu)
{
    return Decode(opcode, cpu).size;
}

// Format an opcode and its operand as a 6502 assembly instruction.
std::string Disassemble6502(unsigned address, unsigned char opcode, unsigned char low, unsigned char high, DebuggerCpu cpu)
{
    const auto& instruction = Decode(opcode, cpu);
    const unsigned operand = unsigned(low) | (unsigned(high) << 8);
    char text[24]{};
    switch (instruction.mode) {
    case IMM: std::snprintf(text, sizeof text, "#&%02X", unsigned(low)); break;
    case ABS: std::snprintf(text, sizeof text, "&%04X", operand); break;
    case ZPG: std::snprintf(text, sizeof text, "&%02X", unsigned(low)); break;
    case ACC: std::snprintf(text, sizeof text, "A"); break;
    case INX:
        if (instruction.size == 3) std::snprintf(text, sizeof text, "(&%04X,X)", operand);
        else std::snprintf(text, sizeof text, "(&%02X,X)", unsigned(low));
        break;
    case INY: std::snprintf(text, sizeof text, "(&%02X),Y", unsigned(low)); break;
    case ZPX: std::snprintf(text, sizeof text, "&%02X,X", unsigned(low)); break;
    case ZPY: std::snprintf(text, sizeof text, "&%02X,Y", unsigned(low)); break;
    case ABX: std::snprintf(text, sizeof text, "&%04X,X", operand); break;
    case ABY: std::snprintf(text, sizeof text, "&%04X,Y", operand); break;
    case IND:
        if (instruction.size == 2) std::snprintf(text, sizeof text, "(&%02X)", unsigned(low));
        else std::snprintf(text, sizeof text, "(&%04X)", operand);
        break;
    case REL: {
        const int displacement = low < 128 ? low : int(low) - 256;
        const unsigned target = (int(address & 0xffff) + 2 + displacement) & 0xffff;
        std::snprintf(text, sizeof text, "&%04X", target);
        break;
    }
    case ZPR: {
        const int displacement = high < 128 ? high : int(high) - 256;
        const unsigned target = (int(address & 0xffff) + 3 + displacement) & 0xffff;
        std::snprintf(text, sizeof text, "&%02X,&%04X", unsigned(low), target);
        break;
    }
    case IMP:
    case ILL:
        break;
    }

    std::string result = instruction.mnemonic;
    if (text[0]) result += std::string(" ") + text;
    return result;
}
