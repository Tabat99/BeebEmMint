// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the supported 6502-family variants and the debugger's instruction size and
// disassembly functions.

#pragma once

#include <string>

// Opcode meanings and instruction lengths can differ between these CPU variants.
enum class DebuggerCpu { NMOS6502, CMOS65SC12, CMOS65C02 };

// Return the instruction length for an opcode on the selected CPU.
int InstructionSize6502(unsigned char opcode, DebuggerCpu cpu = DebuggerCpu::NMOS6502);
// Format an opcode and its operand as a 6502 assembly instruction.
std::string Disassemble6502(unsigned address, unsigned char opcode, unsigned char low, unsigned char high, DebuggerCpu cpu = DebuggerCpu::NMOS6502);
