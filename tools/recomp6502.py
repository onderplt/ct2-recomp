#!/usr/bin/env python3
"""
CT2-Recomp: Clean-Room 6502 + MMC3 Static Recompiler (NES -> C11)

Takes a user-supplied iNES (.nes) ROM (and optional .ips / .bps translation patch)
and statically recompiles PRG-ROM 8 KB banks into native C11 code that links against
the CT2-Recomp NES runtime (src/core/nes_runtime.c).

No copyrighted ROM data is stored in this repository.
"""

import argparse
import os
import struct
import sys
import zlib
from typing import Dict, List, Optional, Tuple

# 6502 Official Opcode Table: opcode -> (mnemonic, mode, length, base_cycles)
OPCODES: Dict[int, Tuple[str, str, int, int]] = {
    0x00: ("BRK", "IMP", 1, 7), 0x01: ("ORA", "IZX", 2, 6), 0x05: ("ORA", "ZP",  2, 3), 0x06: ("ASL", "ZP",  2, 5),
    0x08: ("PHP", "IMP", 1, 3), 0x09: ("ORA", "IMM", 2, 2), 0x0A: ("ASL", "ACC", 1, 2), 0x0D: ("ORA", "ABS", 3, 4),
    0x0E: ("ASL", "ABS", 3, 6), 0x10: ("BPL", "REL", 2, 2), 0x11: ("ORA", "IZY", 2, 5), 0x15: ("ORA", "ZPX", 2, 4),
    0x16: ("ASL", "ZPX", 2, 6), 0x18: ("CLC", "IMP", 1, 2), 0x19: ("ORA", "ABY", 3, 4), 0x1D: ("ORA", "ABX", 3, 4),
    0x1E: ("ASL", "ABX", 3, 7), 0x20: ("JSR", "ABS", 3, 6), 0x21: ("AND", "IZX", 2, 6), 0x24: ("BIT", "ZP",  2, 3),
    0x25: ("AND", "ZP",  2, 3), 0x26: ("ROL", "ZP",  2, 5), 0x28: ("PLP", "IMP", 1, 4), 0x29: ("AND", "IMM", 2, 2),
    0x2A: ("ROL", "ACC", 1, 2), 0x2C: ("BIT", "ABS", 3, 4), 0x2D: ("AND", "ABS", 3, 4), 0x2E: ("ROL", "ABS", 3, 6),
    0x30: ("BMI", "REL", 2, 2), 0x31: ("AND", "IZY", 2, 5), 0x35: ("AND", "ZPX", 2, 4), 0x36: ("ROL", "ZPX", 2, 6),
    0x38: ("SEC", "IMP", 1, 2), 0x39: ("AND", "ABY", 3, 4), 0x3D: ("AND", "ABX", 3, 4), 0x3E: ("ROL", "ABX", 3, 7),
    0x40: ("RTI", "IMP", 1, 6), 0x41: ("EOR", "IZX", 2, 6), 0x45: ("EOR", "ZP",  2, 3), 0x46: ("LSR", "ZP",  2, 5),
    0x48: ("PHA", "IMP", 1, 3), 0x49: ("EOR", "IMM", 2, 2), 0x4A: ("LSR", "ACC", 1, 2), 0x4C: ("JMP", "ABS", 3, 3),
    0x4D: ("EOR", "ABS", 3, 4), 0x4E: ("LSR", "ABS", 3, 6), 0x50: ("BVC", "REL", 2, 2), 0x51: ("EOR", "IZY", 2, 5),
    0x55: ("EOR", "ZPX", 2, 4), 0x56: ("LSR", "ZPX", 2, 6), 0x58: ("CLI", "IMP", 1, 2), 0x59: ("EOR", "ABY", 3, 4),
    0x5D: ("EOR", "ABX", 3, 4), 0x5E: ("LSR", "ABX", 3, 7), 0x60: ("RTS", "IMP", 1, 6), 0x61: ("ADC", "IZX", 2, 6),
    0x65: ("ADC", "ZP",  2, 3), 0x66: ("ROR", "ZP",  2, 5), 0x68: ("PLA", "IMP", 1, 4), 0x69: ("ADC", "IMM", 2, 2),
    0x6A: ("ROR", "ACC", 1, 2), 0x6C: ("JMP", "IND", 3, 5), 0x6D: ("ADC", "ABS", 3, 4), 0x6E: ("ROR", "ABS", 3, 6),
    0x70: ("BVS", "REL", 2, 2), 0x71: ("ADC", "IZY", 2, 5), 0x75: ("ADC", "ZPX", 2, 4), 0x76: ("ROR", "ZPX", 2, 6),
    0x78: ("SEI", "IMP", 1, 2), 0x79: ("ADC", "ABY", 3, 4), 0x7D: ("ADC", "ABX", 3, 4), 0x7E: ("ROR", "ABX", 3, 7),
    0x81: ("STA", "IZX", 2, 6), 0x84: ("STY", "ZP",  2, 3), 0x85: ("STA", "ZP",  2, 3), 0x86: ("STX", "ZP",  2, 3),
    0x88: ("DEY", "IMP", 1, 2), 0x8A: ("TXA", "IMP", 1, 2), 0x8C: ("STY", "ABS", 3, 4), 0x8D: ("STA", "ABS", 3, 4),
    0x8E: ("STX", "ABS", 3, 4), 0x90: ("BCC", "REL", 2, 2), 0x91: ("STA", "IZY", 2, 6), 0x94: ("STY", "ZPX", 2, 4),
    0x95: ("STA", "ZPX", 2, 4), 0x96: ("STX", "ZPY", 2, 4), 0x98: ("TYA", "IMP", 1, 2), 0x99: ("STA", "ABY", 3, 5),
    0x9A: ("TXS", "IMP", 1, 2), 0x9D: ("STA", "ABX", 3, 5), 0xA0: ("LDY", "IMM", 2, 2), 0xA1: ("LDA", "IZX", 2, 6),
    0xA2: ("LDX", "IMM", 2, 2), 0xA4: ("LDY", "ZP",  2, 3), 0xA5: ("LDA", "ZP",  2, 3), 0xA6: ("LDX", "ZP",  2, 3),
    0xA8: ("TAY", "IMP", 1, 2), 0xA9: ("LDA", "IMM", 2, 2), 0xAA: ("TAX", "IMP", 1, 2), 0xAC: ("LDY", "ABS", 3, 4),
    0xAD: ("LDA", "ABS", 3, 4), 0xAE: ("LDX", "ABS", 3, 4), 0xB0: ("BCS", "REL", 2, 2), 0xB1: ("LDA", "IZY", 2, 5),
    0xB4: ("LDY", "ZPX", 2, 4), 0xB5: ("LDA", "ZPX", 2, 4), 0xB6: ("LDX", "ZPY", 2, 4), 0xB8: ("CLV", "IMP", 1, 2),
    0xB9: ("LDA", "ABY", 3, 4), 0xBA: ("TSX", "IMP", 1, 2), 0xBC: ("LDY", "ABX", 3, 4), 0xBD: ("LDA", "ABX", 3, 4),
    0xBE: ("LDX", "ABY", 3, 4), 0xC0: ("CPY", "IMM", 2, 2), 0xC1: ("CMP", "IZX", 2, 6), 0xC4: ("CPY", "ZP",  2, 3),
    0xC5: ("CMP", "ZP",  2, 3), 0xC6: ("DEC", "ZP",  2, 5), 0xC8: ("INY", "IMP", 1, 2), 0xC9: ("CMP", "IMM", 2, 2),
    0xCA: ("DEX", "IMP", 1, 2), 0xCC: ("CPY", "ABS", 3, 4), 0xCD: ("CMP", "ABS", 3, 4), 0xCE: ("DEC", "ABS", 3, 6),
    0xD0: ("BNE", "REL", 2, 2), 0xD1: ("CMP", "IZY", 2, 5), 0xD5: ("CMP", "ZPX", 2, 4), 0xD6: ("DEC", "ZPX", 2, 6),
    0xD8: ("CLD", "IMP", 1, 2), 0xD9: ("CMP", "ABY", 3, 4), 0xDD: ("CMP", "ABX", 3, 4), 0xDE: ("DEC", "ABX", 3, 7),
    0xE0: ("CPX", "IMM", 2, 2), 0xE1: ("SBC", "IZX", 2, 6), 0xE4: ("CPX", "ZP",  2, 3), 0xE5: ("SBC", "ZP",  2, 3),
    0xE6: ("INC", "ZP",  2, 5), 0xE8: ("INX", "IMP", 1, 2), 0xE9: ("SBC", "IMM", 2, 2), 0xEA: ("NOP", "IMP", 1, 2),
    0xEC: ("CPX", "ABS", 3, 4), 0xED: ("SBC", "ABS", 3, 4), 0xEE: ("INC", "ABS", 3, 6), 0xF0: ("BEQ", "REL", 2, 2),
    0xF1: ("SBC", "IZY", 2, 5), 0xF5: ("SBC", "ZPX", 2, 4), 0xF6: ("INC", "ZPX", 2, 6), 0xF8: ("SED", "IMP", 1, 2),
    0xF9: ("SBC", "ABY", 3, 4), 0xFD: ("SBC", "ABX", 3, 4), 0xFE: ("INC", "ABX", 3, 7),
}


def apply_ips(src: bytes, patch: bytes) -> bytes:
    if len(patch) < 8 or patch[:5] != b"PATCH":
        raise ValueError("Invalid IPS header")
    buf = bytearray(src)
    pos = 5
    while pos + 3 <= len(patch):
        if patch[pos:pos + 3] == b"EOF":
            pos += 3
            if pos + 3 == len(patch):
                trunc = (patch[pos] << 16) | (patch[pos + 1] << 8) | patch[pos + 2]
                del buf[trunc:]
            return bytes(buf)
        offset = (patch[pos] << 16) | (patch[pos + 1] << 8) | patch[pos + 2]
        pos += 3
        size = (patch[pos] << 8) | patch[pos + 1]
        pos += 2
        if size == 0:
            rle_len = (patch[pos] << 8) | patch[pos + 1]
            val = patch[pos + 2]
            pos += 3
            if offset + rle_len > len(buf):
                buf.extend(b"\x00" * (offset + rle_len - len(buf)))
            buf[offset:offset + rle_len] = bytes([val]) * rle_len
        else:
            data = patch[pos:pos + size]
            pos += size
            if offset + size > len(buf):
                buf.extend(b"\x00" * (offset + size - len(buf)))
            buf[offset:offset + size] = data
    raise ValueError("Missing EOF in IPS patch")


def parse_ines(rom_bytes: bytes) -> Tuple[bytes, bytes, int]:
    if len(rom_bytes) < 16 or rom_bytes[:4] != b"NES\x1a":
        raise ValueError("Not a valid iNES (.nes) ROM")
    prg_banks_16k = rom_bytes[4]
    chr_banks_8k = rom_bytes[5]
    flags6, flags7 = rom_bytes[6], rom_bytes[7]
    mapper = (flags6 >> 4) | (flags7 & 0xF0)
    trainer = 512 if (flags6 & 0x04) else 0
    prg_size = prg_banks_16k * 16384
    chr_size = chr_banks_8k * 8192
    prg = rom_bytes[16 + trainer:16 + trainer + prg_size]
    chr_data = rom_bytes[16 + trainer + prg_size:16 + trainer + prg_size + chr_size]
    return prg, chr_data, mapper


def discover_code_offsets(prg_bank: bytes, base_addr: int, entry_addrs: List[int]) -> set:
    """Recursive-descent code discovery within an 8 KB PRG bank."""
    visited = set()
    queue = [a for a in entry_addrs if base_addr <= a < base_addr + len(prg_bank)]
    while queue:
        addr = queue.pop()
        if addr in visited or not (base_addr <= addr < base_addr + len(prg_bank)):
            continue
        off = addr - base_addr
        op = prg_bank[off]
        if op not in OPCODES:
            continue
        mnem, mode, length, _ = OPCODES[op]
        if off + length > len(prg_bank):
            continue
        visited.add(addr)
        next_addr = addr + length

        if mode == "REL":
            rel = struct.unpack("b", bytes([prg_bank[off + 1]]))[0]
            target = (next_addr + rel) & 0xFFFF
            queue.append(target)
            queue.append(next_addr)
        elif mnem == "JMP":
            if mode == "ABS":
                target = prg_bank[off + 1] | (prg_bank[off + 2] << 8)
                queue.append(target)
        elif mnem == "JSR":
            target = prg_bank[off + 1] | (prg_bank[off + 2] << 8)
            queue.append(target)
            queue.append(next_addr)
        elif mnem in ("RTS", "RTI", "BRK"):
            continue
        else:
            queue.append(next_addr)
    return visited


def emit_instruction(addr: int, prg_bank: bytes, base_addr: int) -> Tuple[str, int]:
    off = addr - base_addr
    op = prg_bank[off]
    mnem, mode, length, cycles = OPCODES[op]
    b1 = prg_bank[off + 1] if length >= 2 else 0
    b2 = prg_bank[off + 2] if length >= 3 else 0
    imm16 = b1 | (b2 << 8)
    next_pc = (addr + length) & 0xFFFF

    # Addressing helper expression
    if mode == "IMM":
        ea = None
        val_expr = f"0x{b1:02X}u"
    elif mode == "ZP":
        ea = f"0x{b1:04X}u"
    elif mode == "ZPX":
        ea = f"((uint16_t)((0x{b1:02X}u + nes->x) & 0xFFu))"
    elif mode == "ZPY":
        ea = f"((uint16_t)((0x{b1:02X}u + nes->y) & 0xFFu))"
    elif mode == "ABS":
        ea = f"0x{imm16:04X}u"
    elif mode == "ABX":
        ea = f"((uint16_t)(0x{imm16:04X}u + nes->x))"
    elif mode == "ABY":
        ea = f"((uint16_t)(0x{imm16:04X}u + nes->y))"
    elif mode == "IZX":
        ea = f"recomp_izx(nes, 0x{b1:02X}u)"
    elif mode == "IZY":
        ea = f"recomp_izy(nes, 0x{b1:02X}u)"
    else:
        ea = None

    lines = [f"nes->pc = 0x{next_pc:04X}u; nes->total_cycles += {cycles};"]

    if mnem == "LDA":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->a = {v}; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "LDX":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->x = {v}; ct2_nes_set_zn(nes, nes->x);")
    elif mnem == "LDY":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->y = {v}; ct2_nes_set_zn(nes, nes->y);")
    elif mnem == "STA":
        lines.append(f"ct2_nes_write(nes, {ea}, nes->a);")
    elif mnem == "STX":
        lines.append(f"ct2_nes_write(nes, {ea}, nes->x);")
    elif mnem == "STY":
        lines.append(f"ct2_nes_write(nes, {ea}, nes->y);")
    elif mnem == "TAX":
        lines.append("nes->x = nes->a; ct2_nes_set_zn(nes, nes->x);")
    elif mnem == "TAY":
        lines.append("nes->y = nes->a; ct2_nes_set_zn(nes, nes->y);")
    elif mnem == "TXA":
        lines.append("nes->a = nes->x; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "TYA":
        lines.append("nes->a = nes->y; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "TSX":
        lines.append("nes->x = nes->sp; ct2_nes_set_zn(nes, nes->x);")
    elif mnem == "TXS":
        lines.append("nes->sp = nes->x;")
    elif mnem == "PHA":
        lines.append("ct2_nes_push(nes, nes->a);")
    elif mnem == "PHP":
        lines.append("ct2_nes_push(nes, (uint8_t)(nes->p | CT2_FLAG_B | CT2_FLAG_U));")
    elif mnem == "PLA":
        lines.append("nes->a = ct2_nes_pop(nes); ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "PLP":
        lines.append("nes->p = (uint8_t)((ct2_nes_pop(nes) & ~CT2_FLAG_B) | CT2_FLAG_U);")
    elif mnem == "AND":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->a &= {v}; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "ORA":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->a |= {v}; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "EOR":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"nes->a ^= {v}; ct2_nes_set_zn(nes, nes->a);")
    elif mnem == "BIT":
        lines.append(f"{{ uint8_t v = ct2_nes_read(nes, {ea}); nes->p = (uint8_t)((nes->p & ~(CT2_FLAG_Z|CT2_FLAG_V|CT2_FLAG_N)) | ((nes->a & v)==0 ? CT2_FLAG_Z : 0u) | (v & 0xC0u)); }}")
    elif mnem == "ADC":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"recomp_adc(nes, {v});")
    elif mnem == "SBC":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"recomp_adc(nes, (uint8_t)(~({v})));")
    elif mnem == "CMP":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"recomp_cmp(nes, nes->a, {v});")
    elif mnem == "CPX":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"recomp_cmp(nes, nes->x, {v});")
    elif mnem == "CPY":
        v = val_expr if mode == "IMM" else f"ct2_nes_read(nes, {ea})"
        lines.append(f"recomp_cmp(nes, nes->y, {v});")
    elif mnem == "INX":
        lines.append("nes->x++; ct2_nes_set_zn(nes, nes->x);")
    elif mnem == "INY":
        lines.append("nes->y++; ct2_nes_set_zn(nes, nes->y);")
    elif mnem == "DEX":
        lines.append("nes->x--; ct2_nes_set_zn(nes, nes->x);")
    elif mnem == "DEY":
        lines.append("nes->y--; ct2_nes_set_zn(nes, nes->y);")
    elif mnem == "INC":
        lines.append(f"{{ uint16_t a = {ea}; uint8_t v = (uint8_t)(ct2_nes_read(nes, a) + 1u); ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "DEC":
        lines.append(f"{{ uint16_t a = {ea}; uint8_t v = (uint8_t)(ct2_nes_read(nes, a) - 1u); ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "ASL":
        if mode == "ACC":
            lines.append("nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((nes->a >> 7) & 1u)); nes->a <<= 1; ct2_nes_set_zn(nes, nes->a);")
        else:
            lines.append(f"{{ uint16_t a = {ea}; uint8_t v = ct2_nes_read(nes, a); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v <<= 1; ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "LSR":
        if mode == "ACC":
            lines.append("nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (nes->a & 1u)); nes->a >>= 1; ct2_nes_set_zn(nes, nes->a);")
        else:
            lines.append(f"{{ uint16_t a = {ea}; uint8_t v = ct2_nes_read(nes, a); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v >>= 1; ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "ROL":
        if mode == "ACC":
            lines.append("{ uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((nes->a >> 7) & 1u)); nes->a = (uint8_t)((nes->a << 1) | c); ct2_nes_set_zn(nes, nes->a); }")
        else:
            lines.append(f"{{ uint16_t a = {ea}; uint8_t v = ct2_nes_read(nes, a); uint8_t c = nes->p & CT2_FLAG_C; nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | ((v >> 7) & 1u)); v = (uint8_t)((v << 1) | c); ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "ROR":
        if mode == "ACC":
            lines.append("{ uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (nes->a & 1u)); nes->a = (uint8_t)((nes->a >> 1) | c); ct2_nes_set_zn(nes, nes->a); }")
        else:
            lines.append(f"{{ uint16_t a = {ea}; uint8_t v = ct2_nes_read(nes, a); uint8_t c = (uint8_t)((nes->p & CT2_FLAG_C) << 7); nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (v & 1u)); v = (uint8_t)((v >> 1) | c); ct2_nes_write(nes, a, v); ct2_nes_set_zn(nes, v); }}")
    elif mnem == "CLC": lines.append("nes->p &= ~CT2_FLAG_C;")
    elif mnem == "SEC": lines.append("nes->p |= CT2_FLAG_C;")
    elif mnem == "CLI": lines.append("nes->p &= ~CT2_FLAG_I;")
    elif mnem == "SEI": lines.append("nes->p |= CT2_FLAG_I;")
    elif mnem == "CLV": lines.append("nes->p &= ~CT2_FLAG_V;")
    elif mnem == "CLD": lines.append("nes->p &= ~CT2_FLAG_D;")
    elif mnem == "SED": lines.append("nes->p |= CT2_FLAG_D;")
    elif mnem == "NOP": pass
    elif mnem == "JMP":
        if mode == "ABS":
            lines.append(f"nes->pc = 0x{imm16:04X}u;")
        else:
            lines.append(f"nes->pc = recomp_ind16(nes, 0x{imm16:04X}u);")
    elif mnem == "JSR":
        ret = (next_pc - 1) & 0xFFFF
        lines.append(f"ct2_nes_push(nes, 0x{(ret >> 8):02X}u); ct2_nes_push(nes, 0x{(ret & 0xFF):02X}u); nes->pc = 0x{imm16:04X}u;")
    elif mnem == "RTS":
        lines.append("{ uint8_t lo = ct2_nes_pop(nes); uint8_t hi = ct2_nes_pop(nes); nes->pc = (uint16_t)(((hi << 8) | lo) + 1u); }")
    elif mnem == "RTI":
        lines.append("{ nes->p = (uint8_t)((ct2_nes_pop(nes) & ~CT2_FLAG_B) | CT2_FLAG_U); uint8_t lo = ct2_nes_pop(nes); uint8_t hi = ct2_nes_pop(nes); nes->pc = (uint16_t)((hi << 8) | lo); }")
    elif mnem == "BRK":
        ret = (next_pc + 1) & 0xFFFF
        lines.append(f"ct2_nes_push(nes, 0x{(ret >> 8):02X}u); ct2_nes_push(nes, 0x{(ret & 0xFF):02X}u); ct2_nes_push(nes, (uint8_t)(nes->p | CT2_FLAG_B | CT2_FLAG_U)); nes->p |= CT2_FLAG_I; nes->pc = (uint16_t)(ct2_nes_read(nes, 0xFFFEu) | (ct2_nes_read(nes, 0xFFFFu) << 8));")
    elif mode == "REL":
        rel = struct.unpack("b", bytes([b1]))[0]
        target = (next_pc + rel) & 0xFFFF
        cond_map = {
            "BPL": "(nes->p & CT2_FLAG_N) == 0",
            "BMI": "(nes->p & CT2_FLAG_N) != 0",
            "BVC": "(nes->p & CT2_FLAG_V) == 0",
            "BVS": "(nes->p & CT2_FLAG_V) != 0",
            "BCC": "(nes->p & CT2_FLAG_C) == 0",
            "BCS": "(nes->p & CT2_FLAG_C) != 0",
            "BNE": "(nes->p & CT2_FLAG_Z) == 0",
            "BEQ": "(nes->p & CT2_FLAG_Z) != 0",
        }
        extra = 2 if ((target & 0xFF00) != (next_pc & 0xFF00)) else 1
        lines.append(f"if ({cond_map[mnem]}) {{ nes->pc = 0x{target:04X}u; nes->total_cycles += {extra}; }}")

    return " ".join(lines), length


def generate_c_recomp(prg: bytes, out_dir: str) -> Tuple[str, str, int]:
    os.makedirs(out_dir, exist_ok=True)
    prg_crc = zlib.crc32(prg) & 0xFFFFFFFF
    num_8k_banks = len(prg) // 8192

    # Read hardware vectors from the last 8 KB bank ($E000-$FFFF)
    last_bank = prg[-8192:]
    nmi_vec = last_bank[0x1FFA] | (last_bank[0x1FFB] << 8)
    rst_vec = last_bank[0x1FFC] | (last_bank[0x1FFD] << 8)
    irq_vec = last_bank[0x1FFE] | (last_bank[0x1FFF] << 8)

    h_path = os.path.join(out_dir, "recomp_prg.h")
    c_path = os.path.join(out_dir, "recomp_prg.c")

    with open(h_path, "w", encoding="utf-8") as hf:
        hf.write("#ifndef CT2_RECOMP_PRG_H\n#define CT2_RECOMP_PRG_H\n\n")
        hf.write('#include "nes_runtime.h"\n\n')
        hf.write(f"#define CT2_RECOMP_PRG_CRC32 0x{prg_crc:08X}u\n")
        hf.write("bool ct2_recomp_dispatch(ct2_nes_t *nes, uint8_t bank, uint16_t pc);\n\n")
        hf.write("#endif /* CT2_RECOMP_PRG_H */\n")

    total_insns = 0
    with open(c_path, "w", encoding="utf-8") as cf:
        cf.write("/* Auto-generated by tools/recomp6502.py from user-supplied ROM. Do not commit. */\n")
        cf.write('#include "recomp_prg.h"\n\n')
        cf.write("""static inline uint16_t recomp_izx(ct2_nes_t *nes, uint8_t zp) {
    uint8_t p = (uint8_t)(zp + nes->x);
    return (uint16_t)(ct2_nes_read(nes, p) | (ct2_nes_read(nes, (uint8_t)(p + 1u)) << 8));
}
static inline uint16_t recomp_izy(ct2_nes_t *nes, uint8_t zp) {
    uint16_t base = (uint16_t)(ct2_nes_read(nes, zp) | (ct2_nes_read(nes, (uint8_t)(zp + 1u)) << 8));
    return (uint16_t)(base + nes->y);
}
static inline uint16_t recomp_ind16(ct2_nes_t *nes, uint16_t ptr) {
    uint16_t hi_addr = (uint16_t)((ptr & 0xFF00u) | ((ptr + 1u) & 0x00FFu));
    return (uint16_t)(ct2_nes_read(nes, ptr) | (ct2_nes_read(nes, hi_addr) << 8));
}
static inline void recomp_adc(ct2_nes_t *nes, uint8_t v) {
    uint16_t sum = (uint16_t)nes->a + (uint16_t)v + (uint16_t)(nes->p & CT2_FLAG_C);
    uint8_t res = (uint8_t)sum;
    uint8_t ovf = (uint8_t)((~(nes->a ^ v) & (nes->a ^ res) & 0x80u) ? CT2_FLAG_V : 0u);
    nes->p = (uint8_t)((nes->p & ~(CT2_FLAG_C | CT2_FLAG_V)) | (sum > 0xFFu ? CT2_FLAG_C : 0u) | ovf);
    nes->a = res;
    ct2_nes_set_zn(nes, res);
}
static inline void recomp_cmp(ct2_nes_t *nes, uint8_t r, uint8_t v) {
    uint8_t diff = (uint8_t)(r - v);
    nes->p = (uint8_t)((nes->p & ~CT2_FLAG_C) | (r >= v ? CT2_FLAG_C : 0u));
    ct2_nes_set_zn(nes, diff);
}

""")

        # Emit per-bank dispatch functions (fixed last bank at $E000, second-to-last at $C000, switchable at $8000/$A000)
        for bank in range(num_8k_banks):
            bank_data = prg[bank * 8192:(bank + 1) * 8192]
            if bank == num_8k_banks - 1:
                base_addr = 0xE000
                seeds = [rst_vec, nmi_vec, irq_vec]
            elif bank == num_8k_banks - 2:
                base_addr = 0xC000
                seeds = [0xC000]
            else:
                base_addr = 0x8000
                seeds = [0x8000]

            addrs = sorted(discover_code_offsets(bank_data, base_addr, seeds))
            cf.write(f"static bool recomp_bank_{bank:02d}(ct2_nes_t *nes, uint16_t pc) {{\n")
            if not addrs:
                cf.write("    (void)nes; (void)pc;\n    return false;\n}\n\n")
                continue

            cf.write("    switch (pc) {\n")
            for a in addrs:
                stmt, _ = emit_instruction(a, bank_data, base_addr)
                cf.write(f"    case 0x{a:04X}u: {stmt} return true;\n")
                total_insns += 1
            cf.write("    default: return false;\n    }\n}\n\n")

        cf.write("bool ct2_recomp_dispatch(ct2_nes_t *nes, uint8_t bank, uint16_t pc) {\n")
        cf.write("    switch (bank) {\n")
        for bank in range(num_8k_banks):
            cf.write(f"    case {bank}u: return recomp_bank_{bank:02d}(nes, pc);\n")
        cf.write("    default: return false;\n    }\n}\n")

    return h_path, c_path, total_insns


def main() -> int:
    ap = argparse.ArgumentParser(description="CT2-Recomp 6502 -> C11 Static Recompiler")
    ap.add_argument("--rom", required=True, help="Path to user-supplied .nes ROM")
    ap.add_argument("--patch", default="", help="Optional .ips language patch")
    ap.add_argument("--out", default="generated", help="Output directory for generated C files")
    args = ap.parse_args()

    with open(args.rom, "rb") as f:
        rom_bytes = f.read()

    if args.patch:
        with open(args.patch, "rb") as f:
            patch_bytes = f.read()
        rom_bytes = apply_ips(rom_bytes, patch_bytes)
        print(f"[recomp6502] Applied IPS patch: {args.patch}")

    prg, chr_data, mapper = parse_ines(rom_bytes)
    prg_crc = zlib.crc32(prg) & 0xFFFFFFFF
    print(f"[recomp6502] Mapper={mapper}, PRG={len(prg)//1024}KB ({len(prg)//8192}x8KB banks), CHR={len(chr_data)//1024}KB, PRG_CRC32=0x{prg_crc:08X}")

    h_path, c_path, total_insns = generate_c_recomp(prg, args.out)
    print(f"[recomp6502] Generated {total_insns} statically recompiled 6502 instructions -> {c_path} / {h_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
