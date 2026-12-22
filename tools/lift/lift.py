#!/usr/bin/env python3
"""The x86-32 -> C lifter (M4): every function of SSFIV.exe as a C function `void f_<addr>(CPU *c)`.

What it does: reads private/analysis/functions.json (tools/funcs/discover.py), walks each function again with the final
list of starts, translates every instruction (emit_int / emit_x87 / emit_sse) and its control flow:
  * jumps inside the function are `goto`; a switch table is a C `switch` on the address read from the table;
  * a direct call pushes the return address on the guest stack and calls the lifted function; registers live in C
    locals and are written back to CPU around calls (SYNC) and read again after (LOAD);
  * `ret n` pops the return address and n bytes and returns; a jump to another function is a tail call;
  * indirect calls and jumps go through usf_icall (the runtime's address -> function table, imports included).
A function with an instruction not handled yet becomes a stub that stops with its address and the reason, and is
counted in the census. Output (game-derived, so in private/): lifted_NNN.c files, lifted.h, lifted_table.c.
What it does not do: run anything, or check the result (tools/lift/difftest does that against the original code).

usage: .venv/bin/python -I tools/lift/lift.py [--out private/lifted] [--only 0x401000,...] [--per-file 400]
"""
import argparse
import collections
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "funcs"))
from capstone import CS_ARCH_X86, CS_MODE_32, Cs  # noqa: E402
from capstone import x86 as X  # noqa: E402

import emit_int  # noqa: E402
import emit_sse  # noqa: E402
import emit_x87  # noqa: E402
from descent import Descent  # noqa: E402
from ops import Ops, Unsupported, hexu  # noqa: E402
from pe32 import DEFAULT_GAME, Image  # noqa: E402

REGS = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
FLAGS = ("fk", "fr", "fa", "fb")
# registers and lazy flags go to CPU around calls and returns; loads nobody uses are removed by clang
SYNC = " ".join("c->%s = %s;" % (r, r) for r in REGS + FLAGS)
LOAD = " ".join("%s = c->%s;" % (r, r) for r in REGS + FLAGS)
# Compiled code never passes flags through a call or a return; only hand-written helpers do. So the flags go along only
# where the other side reads them (FuncLifter.flag_walk, flags_needed): marks in the text, filled in at the end:
#   @i<address>@ before a call or jump to a function, @o<address>@ after a call of it, @r<address>@ at its returns,
#   @e<address>@ at its entry
SYNC_R = " ".join("c->%s = %s;" % (r, r) for r in REGS)
LOAD_R = " ".join("%s = c->%s;" % (r, r) for r in REGS)
SYNC_F = " ".join("c->%s = %s;" % (r, r) for r in FLAGS)
LOAD_F = " ".join("%s = c->%s;" % (r, r) for r in FLAGS)
FLAG_ALL = {"add", "sub", "cmp", "test", "and", "or", "xor", "neg", "adc", "sbb", "mul", "imul", "comiss", "ucomiss", "comisd",
            "ucomisd", "fcomi", "fucomi", "fcompi", "fucompi", "fcomip", "fucomip", "popfd", "xadd", "cmpxchg", "bsf", "bsr"}
FLAG_READ = {"adc", "sbb", "rcl", "rcr", "pushfd", "lahf", "loope", "loopne", "cmc", "into", "salc", "das", "daa", "aaa", "aas"}
JCC = {"jo", "jno", "jb", "jae", "je", "jne", "jbe", "ja", "js", "jns", "jp", "jnp", "jl", "jge", "jle", "jg"}
# Functions of the game's own C library replaced by native code (runtime/src/crt_native.c): the lifted version of
# MSVC's memcpy/memmove copies 4 bytes per loop turn through the guest-address macros (rep movsd); it was 7.5% of the
# game's main thread in a fight on a Galaxy A32. Only for SSFIV.exe (--exe).
NATIVE = {"SSFIV.exe": {0x8C5290: "usf_crt_memmove"}}
HEADER = '#include "usf/cpu.h"\n#include "usf/flags.h"\n#include "usf/x87.h"\n#include "lifted.h"\n'


def write_if_changed(path, text):
    """writes only a file whose content changed (the unchanged objects need no new compile)"""
    try:
        if open(path).read() == text:
            return
    except OSError:
        pass
    with open(path, "w") as fh:
        fh.write(text)


def fname(a):
    return "f_%08X" % a


class FuncLifter:
    def __init__(self, img, md, f, starts, noreturn):
        self.img, self.md, self.f = img, md, f
        self.starts, self.noreturn = starts, noreturn
        self.tables = {t.jump_at: t for t in f.tables}
        self.partial = []
        self.uses_esp0 = False
        self.kind = ""
        self.ordered = False
        self.calls, self.tails = set(), set()      # functions called and jumped to
        self.drops_return = False                  # returns to its caller's caller, or somewhere else (see returns_elsewhere)

    def decode(self, a):
        off = a - self.img.text_start
        for ins in self.md.disasm(self.img.mem[a - self.img.base: a - self.img.base + 16], a, 1):
            return ins
        raise Unsupported("undecodable at %08X" % a)

    def tail(self, t):
        self.tails.add(t)
        return "{ %s@i%08X@ %s(c); return; }" % (SYNC_R, t, fname(t))

    def goto(self, t):
        if t in self.f.insns:
            return "goto L_%08X;" % t
        if t in self.starts:
            return self.tail(t)
        self.tails.add(t)
        return self.leave(t)

    def leave(self, t):
        """the rest of the function runs in the interpreter, from address t (int) or C expression t"""
        self.uses_esp0 = True
        return "{ %s usf_jump(c, %s, esp0); return; }" % (SYNC, hexu(t) if isinstance(t, int) else t)

    def control(self, ins, o):
        """C for a control-flow instruction, or None if it is not one."""
        m, a, nxt = ins.mnemonic, ins.address, ins.address + ins.size
        ops = ins.operands
        if m in JCC:
            return ["if (%s) %s" % (emit_int.cond(m[1:]), self.goto(ops[0].imm & 0xFFFFFFFF))]
        if m in ("loop", "loope", "loopne", "jecxz"):
            t = self.goto(ops[0].imm & 0xFFFFFFFF)
            if m == "jecxz":
                return ["if (!ecx) %s" % t]
            extra = {"loop": "", "loope": " && CC_E(fk, fr, fa, fb)", "loopne": " && !CC_E(fk, fr, fa, fb)"}[m]
            return ["ecx--; if (ecx%s) %s" % (extra, t)]
        if m == "jmp":
            op = ops[0]
            if op.type == X.X86_OP_IMM:
                return [self.goto(op.imm & 0xFFFFFFFF)]
            tab = self.tables.get(a)
            target = o.read(op, 4)
            if tab is not None:
                tg = set(tab.targets)
                if not tab.bounded:                          # no known bound: the index can also be negative
                    tg |= {x for x in (self.img.u32(tab.table + k) for k in range(-64, 0, 4)) if x is not None}
                cases = " ".join("case %s: %s" % (hexu(t), self.goto(t)) for t in sorted(tg)
                                 if t in self.f.insns or t in self.starts)   # a target that is a start: tail call
                return ["{ uint32_t t = %s; switch (t) { %s default: %s } }" % (target, cases, self.leave("t"))]
            m_ = op.mem if op.type == X.X86_OP_MEM else None
            if m_ is not None and m_.base == 0 and m_.index != 0 and m_.scale == 4 and \
                    self.img.in_text(m_.disp & 0xFFFFFFFF):
                # an unrecognised table in .text (e.g. a negative index): every code entry near it is a case,
                # anything else goes through usf_icall
                base = m_.disp & 0xFFFFFFFF
                near = {self.img.u32(base + k) for k in range(-64, 260, 4)}
                cases = " ".join("case %s: %s" % (hexu(t), self.goto(t)) for t in sorted(x for x in near if x is not None)
                                 if t in self.f.insns or t in self.starts)
                if cases:
                    return ["{ uint32_t t = %s; switch (t) { %s default: %s } }" % (target, cases, self.leave("t"))]
            return ["{ uint32_t t = %s; %s }" % (target, self.leave("t"))]
        if m == "call":
            op = ops[0]
            push = "esp -= 4u; W32(esp, %s);" % hexu(nxt)
            if op.type == X.X86_OP_IMM:
                t = op.imm & 0xFFFFFFFF
                if t == nxt:                                        # call $+5: pushes its own address (get EIP)
                    return [push]
                self.calls.add(t)
                after = " " + self.leave(nxt) if t in self.noreturn else ""
                if t in self.starts:
                    return ["%s %s@i%08X@ %s(c); %s@o%08X@%s" % (push, SYNC_R, t, fname(t), LOAD_R, t, after)]
                return ["%s %s usf_icall(c, %s); %s%s" % (push, SYNC, hexu(t), LOAD, after)]
            return ["{ uint32_t t = %s; %s %s usf_icall(c, t); %s }" % (o.read(op, 4), push, SYNC_R, LOAD_R + (" " + LOAD_F if a in self.icall_flags else ""))]
        if m in ("ret", "retn", "repz ret", "rep ret", "repz retn"):
            n = ops[0].imm if ops else 0
            return ["esp += %du; %s@r%08X@ return;" % (4 + n, SYNC_R, self.f.start)]
        return None

    def lift(self):
        f = self.f
        if not f.insns:
            raise Unsupported("empty function")
        addrs = sorted(f.insns)
        decoded = [self.decode(a) for a in addrs]
        targets = {f.start}
        for ins in decoded:
            if ins.mnemonic in JCC or ins.mnemonic in ("jmp", "loop", "loope", "loopne", "jecxz"):
                op = ins.operands[0]
                if op.type == X.X86_OP_IMM:
                    targets.add(op.imm & 0xFFFFFFFF)
        for t in f.tables:
            targets.update(t.targets)
            if not t.bounded:
                targets.update(self.img.u32(t.table + k) for k in range(-64, 0, 4))
        for ins in decoded:                                  # cases of the guarded switch for unrecognised tables
            if ins.mnemonic == "jmp" and ins.operands[0].type == X.X86_OP_MEM and ins.address not in self.tables:
                m_ = ins.operands[0].mem
                if m_.base == 0 and m_.index != 0 and m_.scale == 4 and self.img.in_text(m_.disp & 0xFFFFFFFF):
                    targets.update(self.img.u32((m_.disp & 0xFFFFFFFF) + k) for k in range(-64, 260, 4))
        for i, ins in enumerate(decoded):                    # fall-through to a non-adjacent address needs a label
            nxt = ins.address + ins.size
            if nxt in f.insns and (i + 1 >= len(decoded) or decoded[i + 1].address != nxt):
                targets.add(nxt)
        self.walk_flags({i.address: i for i in decoded}, f.start)
        body = []
        for i, ins in enumerate(decoded):
            o = Ops(ins)
            if ins.address in targets:
                body.append("L_%08X:" % ins.address)
            try:
                stmts = self.control(ins, o)
                terminal = stmts is not None and ins.mnemonic in ("jmp", "ret", "retn", "repz ret", "rep ret", "repz retn")
                if stmts is None:
                    for em in (emit_int, emit_x87, emit_sse):
                        stmts = em.emit(ins, o)
                        if stmts is not None:
                            break
                    if stmts is None:
                        raise Unsupported(ins.mnemonic)
                    if ins.mnemonic in ("int3", "ud2", "hlt"):      # an exception: the interpreter raises it
                        stmts = [self.leave(ins.address)]
                        terminal = True
            except Unsupported as e:
                # only this instruction stops (with its address); the function's other paths stay lifted
                # (e.g. Crypto++ keeps AES-NI and plain paths in one function and picks one by CPUID)
                self.partial.append(str(e))
                why = str(e).replace("*/", "")
                if self.steppable(ins):
                    stmts = ["/* not lifted: %s */ %s usf_step(c, %s); %s" % (why, SYNC, hexu(ins.address), LOAD)]
                    terminal = False
                else:
                    stmts = ["/* not lifted: %s */ %s" % (why, self.leave(ins.address))]
                    terminal = True
            if ins.mnemonic == "call" and ins.operands[0].type == X.X86_OP_IMM and \
                    (ins.operands[0].imm & 0xFFFFFFFF) in self.noreturn:
                terminal = True
            body.append("    /* %08X %s %s */ " % (ins.address, ins.mnemonic, ins.op_str) + " ".join(stmts))
            if not terminal:
                nxt = ins.address + ins.size
                if i + 1 >= len(decoded) or decoded[i + 1].address != nxt:
                    if nxt in f.insns:
                        body.append("    goto L_%08X;" % nxt)
                    elif nxt in self.starts:
                        body.append("    " + self.tail(nxt))
                    else:
                        body.append("    " + self.leave(nxt))
        self.drops_return = self.returns_elsewhere({i.address: i for i in decoded}, f.start)
        guarded = any(self.touches_seh(ins) for ins in decoded)
        if guarded:
            self.kind = "guarded"
        elif self.switches_stack(decoded):
            self.kind = "interpreted"
            return "void %s(CPU *c) { usf_interp(c, %s); }   /* switches stacks */\n" % (fname(f.start), hexu(f.start))
        self.ordered = self.needs_order(decoded)
        name = fname(f.start) + ("_body" if guarded else "")
        head = ["%svoid %s(CPU *c) {" % ("static " if guarded else "", name),
                "    uint32_t " + ", ".join("%s = c->%s" % (r, r) for r in REGS) + ";",
                "    uint32_t fk = 0, fr = 0, fa = 0, fb = 0;@e%08X@" % f.start,
                "    (void)fk; (void)fr; (void)fa; (void)fb;"]
        if self.uses_esp0:
            head.append("    const uint32_t esp0 = esp;")
        if addrs[0] != f.start:
            head.append("    goto L_%08X;" % f.start)
        tail = ["}"]
        if guarded:
            tail.append("void %s(CPU *c) { usf_guarded(c, %s); }" % (fname(f.start), name))
        text = "\n".join(head + body + tail) + "\n"
        return '#include "usf/ordered_on.h"\n' + text + '#include "usf/ordered_off.h"\n' if self.ordered else text

    @staticmethod
    def steppable(ins):
        """the interpreter knows it and it only goes on to the next instruction: MMX and SSE up to SSE3, a few old ones"""
        m = ins.mnemonic
        if m.startswith(("j", "loop", "call", "ret", "int", "l", "v", "aes", "sha", "sys", "iret", "x", "rd")) and not m.startswith("ldmxcsr"):
            return False
        code = bytes(ins.bytes)
        k = 0
        while code[k] in (0x66, 0xF2, 0xF3, 0x2E, 0x36, 0x3E, 0x26, 0x64, 0x65, 0x67, 0xF0):
            k += 1
        return code[k] == 0x0F and code[k + 1] not in (0x38, 0x3A) and m not in ("ud2", "sysenter", "getsec", "wbinvd", "invd", "cpuid") \
            or m in ("rcl", "rcr")

    @staticmethod
    def needs_order(decoded):
        """lock-free code: atomic instructions, pause, fences, or a loop that only waits for memory to change. Its loads
        and stores keep x86's order on ARM (runtime/include/usf/ordered_on.h)."""
        at = {ins.address: k for k, ins in enumerate(decoded)}
        for k, ins in enumerate(decoded):
            m = ins.mnemonic
            if m.startswith("lock ") or m in ("pause", "mfence", "lfence", "sfence") or \
                    m == "xchg" and any(op.type == X.X86_OP_MEM for op in ins.operands):
                return True
            if m in JCC and ins.operands[0].imm & 0xFFFFFFFF in at and ins.address - 48 < (ins.operands[0].imm & 0xFFFFFFFF) <= ins.address:
                loop = decoded[at[ins.operands[0].imm & 0xFFFFFFFF]:k]
                written, bases, reads, other = set(), set(), False, False
                for i in loop:
                    mem = [op for op in i.operands if op.type == X.X86_OP_MEM]
                    if i.mnemonic in ("cmp", "test"):
                        reads = reads or bool(mem)
                    elif i.mnemonic in ("mov", "movzx") and i.operands[0].type == X.X86_OP_REG and mem:
                        reads = True
                        written.add(i.reg_name(i.operands[0].reg))
                    elif i.mnemonic not in ("nop", "jmp") and i.mnemonic not in JCC:
                        other = True
                    bases |= {i.reg_name(r) for op in mem for r in (op.mem.base, op.mem.index) if r}
                if loop and reads and not other and not written & bases:
                    return True
        return False

    @staticmethod
    def touches_seh(ins):
        """installs or removes an exception handler (writes fs:[0]): the function can be entered again in the middle"""
        for op in ins.operands:
            if op.type == X.X86_OP_MEM and op.mem.segment == X.X86_REG_FS and op.mem.base == 0 and op.mem.index == 0 \
                    and op.mem.disp == 0:
                return True
        return False

    def flag_walk(self, code, start):
        """What the code from `start` does with the flags it finds: (reads them, functions it jumps to or calls with them
        still unchanged, returns with them unchanged)"""
        reads, goes, ret = False, set(), False
        work, seen = [(start, False)], set()
        while work:
            a, carry = work.pop()                            # carry: only the carry flag is still the old one (inc, dec)
            while (a, carry) not in seen:
                if a not in code:
                    if a in self.starts:
                        goes.add(a)
                    break
                seen.add((a, carry))
                ins = code[a]
                m, ops, nxt = ins.mnemonic, ins.operands, a + ins.size
                base = m[5:] if m.startswith("lock ") else m
                cc = m[1:] if m in JCC else base[3:] if base.startswith("set") else base[4:] if base.startswith("cmov") else \
                    "b" if base.startswith("fcmov") or base in FLAG_READ else None
                if cc is not None:
                    if not carry or cc in ("b", "ae", "be", "a"):
                        return True, goes, ret
                    if m in JCC:                              # a jump on flags inc or dec made: go on both ways
                        work.append((ops[0].imm & 0xFFFFFFFF, carry))
                if base in ("inc", "dec"):
                    carry = True
                if base in FLAG_ALL or base in ("shl", "sal", "shr", "sar", "shld", "shrd") and ops[-1].type == X.X86_OP_IMM and ops[-1].imm & 31:
                    break
                if m == "call":
                    if ops[0].type == X.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) in self.starts:
                        goes.add(ops[0].imm & 0xFFFFFFFF)
                    break
                if m in ("ret", "retn", "repz ret", "rep ret", "repz retn"):
                    ret = True
                    break
                if m in ("loop", "jecxz"):
                    work.append((ops[0].imm & 0xFFFFFFFF, carry))
                elif m == "jmp":
                    if ops[0].type == X.X86_OP_IMM:
                        a = ops[0].imm & 0xFFFFFFFF
                        continue
                    if a in self.tables:
                        work.extend((t, carry) for t in self.tables[a].targets)
                    break
                elif m in ("int3", "ud2", "hlt"):
                    break
                a = nxt
        return reads, goes, ret

    def walk_flags(self, code, start):
        """entry: flag_walk from the entry; after: {function called: [flag_walk after each call of it]}"""
        self.entry = self.flag_walk(code, start)
        self.after, self.icall_flags = {}, set()
        for a, ins in code.items():
            if ins.mnemonic == "call":
                w = self.flag_walk(code, a + ins.size)
                op = ins.operands[0]
                if op.type == X.X86_OP_IMM and (op.imm & 0xFFFFFFFF) in self.starts:
                    self.after.setdefault(op.imm & 0xFFFFFFFF, []).append(w)
                elif w[0]:
                    self.icall_flags.add(a)

    def returns_elsewhere(self, code, start):
        """Hand-written helpers of the C library take their own return address off the stack and leave their caller too
        (pop eax; jmp ...), or push an address and "return" to it. As a C function they would come back to the caller.
        Follows the return address (R) through registers and the stack from the entry; true when a path ends elsewhere.
        After a call the depth is only an upper bound (the callee may pop), so nothing is concluded from it alone."""
        REG = {X.X86_REG_EAX: 0, X.X86_REG_ECX: 1, X.X86_REG_EDX: 2, X.X86_REG_EBX: 3, X.X86_REG_EBP: 5, X.X86_REG_ESI: 6,
               X.X86_REG_EDI: 7}
        ESP = X.X86_REG_ESP
        work, seen, steps, last = [(start, ("R",), frozenset(), False, False, None, None)], set(), 0, None
        while work and steps < 4000:
            a, st, hold, gone, unk, frame, first = work.pop()
            while a in code and a not in seen and steps < 4000:
                steps += 1
                seen.add(a)
                ins = code[a]
                m, ops, nxt = ins.mnemonic, ins.operands, a + ins.size
                reg0 = ops[0].reg if ops and ops[0].type == X.X86_OP_REG else None
                eax_imm, last = (last[1] if last and last[0] == a else None), None
                if m == "mov" and reg0 == X.X86_REG_EAX and ops[1].type == X.X86_OP_IMM:
                    last = (nxt, ops[1].imm & 0xFFFFFFFF)
                if m == "push":
                    r = REG.get(ops[0].reg) if ops[0].type == X.X86_OP_REG else None
                    st = st + (("R",) if r is not None and r in hold else (("F", frame),) if r == 5 and frame else ("?",))
                elif m == "pop":
                    v = st[-1] if st else "?"
                    st = st[:-1]
                    if v == "R":
                        gone = True
                        if REG.get(reg0) is not None:
                            hold = hold | {REG[reg0]}
                    else:
                        hold = hold - {REG.get(reg0)}
                        if reg0 == ESP:
                            st, unk = (), True
                    if REG.get(reg0) == 5:
                        frame = v[1] if isinstance(v, tuple) else None
                elif m in ("add", "sub") and REG.get(reg0) == 5 and frame and ops[1].type == X.X86_OP_IMM:
                    k = ((ops[1].imm + 0x80000000) & 0xFFFFFFFF) - 0x80000000
                    frame = (frame[0], frame[1] + (k if m == "sub" else -k))
                    hold = hold - {5}
                elif m == "lea" and REG.get(reg0) == 5 and ops[1].mem.base == ESP and ops[1].mem.index == 0:
                    frame = (st, 4 * (len(st) - 1) - ops[1].mem.disp)          # ebp = entry esp - this
                    hold = hold - {5}
                elif m in ("add", "sub") and reg0 == ESP and ops[1].type == X.X86_OP_IMM:
                    n = ops[1].imm if m == "sub" else -ops[1].imm
                    n = ((n + 0x80000000) & 0xFFFFFFFF) - 0x80000000
                    if n >= 0 and n < 65536:
                        st = st + ("?",) * (n // 4)
                    elif n < 0:
                        k = min(-n // 4, len(st))
                        gone = gone or ("R" in st[len(st) - k:])
                        st = st[:len(st) - k]
                    else:
                        st, unk = (), True
                elif m == "mov" and reg0 == X.X86_REG_EBP and ops[1].type == X.X86_OP_REG and ops[1].reg == ESP:
                    frame = (st, 4 * (len(st) - 1))
                    hold = hold - {5}
                elif m == "leave" or (m == "mov" and reg0 == ESP and ops[1].type == X.X86_OP_REG and ops[1].reg == X.X86_REG_EBP):
                    frame = frame or first                 # ebp was used for something else meanwhile and restored
                    if frame is None:                      # a frame made by someone else: a piece of a function
                        st, unk, gone = (), True, True
                    elif frame[1] < 0 or frame[1] % 4 or 1 + frame[1] // 4 > len(frame[0]):
                        st, unk = (), True
                    else:
                        st, unk = frame[0][:1 + frame[1] // 4], False
                    if m == "leave":
                        st, frame = st[:-1], None
                elif m == "mov" and not unk and reg0 in REG and ops[1].type == X.X86_OP_MEM and ops[1].mem.base == ESP and \
                        ops[1].mem.index == 0 and ops[1].mem.disp % 4 == 0 and 0 <= ops[1].mem.disp // 4 < len(st):
                    hold = hold | {REG[reg0]} if st[-1 - ops[1].mem.disp // 4] == "R" else hold - {REG[reg0]}
                elif m == "mov" and not unk and ops[0].type == X.X86_OP_MEM and ops[0].mem.base == ESP and ops[0].mem.index == 0 and \
                        ops[0].size == 4 and ops[0].mem.disp % 4 == 0 and 0 <= ops[0].mem.disp // 4 < len(st):
                    k = len(st) - 1 - ops[0].mem.disp // 4
                    new = "R" if ops[1].type == X.X86_OP_REG and REG.get(ops[1].reg) in hold else "?"
                    st = st[:k] + (new,) + st[k + 1:]
                elif m == "mov" and reg0 in REG and ops[1].type == X.X86_OP_REG:
                    hold = hold | {REG[reg0]} if REG.get(ops[1].reg) in hold else hold - {REG[reg0]}
                elif m in ("ret", "retn", "repz ret", "rep ret", "repz retn"):
                    if st and st[-1] == "R":
                        break
                    if gone or (st and not unk):
                        return True
                    break
                elif m == "call":
                    if ops[0].type == X.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) == nxt:
                        st = st + ("?",)                       # call $+5
                    elif ops[0].type == X.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) in self.noreturn:
                        break
                    elif ops[0].type == X.X86_OP_IMM and self.moves_stack(ops[0].imm & 0xFFFFFFFF):
                        n = eax_imm if eax_imm is not None and eax_imm < 65536 else None      # mov eax, n; call _chkstk
                        st, unk = (st + ("?",) * (n // 4), unk) if n is not None else ((), True)
                        hold = hold - {0, 1, 2}
                    else:
                        hold, unk = hold - {0, 1, 2}, True
                        if frame is None and ops[0].type == X.X86_OP_IMM and self.makes_frame(ops[0].imm & 0xFFFFFFFF):
                            frame = ((), 0)                    # __EH_prolog and friends: ebp is set for the caller
                elif m == "jmp":
                    if ops[0].type == X.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if t in code:
                            a = t
                            continue
                        if gone and not (st and st[-1] == "R"):
                            return True
                    elif ops[0].type == X.X86_OP_REG and REG.get(ops[0].reg) in hold:
                        pass                                   # jumps to its return address: a return
                    elif gone and a not in self.tables:
                        return True
                    elif a in self.tables:
                        work.extend((t, st, hold, gone, unk, frame, first) for t in self.tables[a].targets if abs(t - a) < 0x10000)
                    break
                elif m in JCC or m in ("loop", "loope", "loopne", "jecxz"):
                    t = ops[0].imm & 0xFFFFFFFF
                    if t in code:
                        work.append((t, st, hold, gone, unk, frame, first))
                elif m in ("int3", "ud2", "hlt"):
                    break
                elif m in ("pushal", "pushaw", "popal", "popaw", "pushfd", "popfd", "enter"):
                    if m == "pushfd":
                        st = st + ("?",)
                    elif m == "popfd":
                        st = st[:-1]
                    elif m == "pushal":
                        st = st + ("?",) * 8
                    elif m == "popal":
                        st = st[:-8]
                    else:
                        st, unk = (), True
                else:
                    if any(op.type == X.X86_OP_REG and op.reg == ESP and (i == 0 or m == "xchg") for i, op in enumerate(ops)) \
                            and m not in ("cmp", "test"):
                        st, unk = (), True                     # any other change of esp (alignment, xchg)
                    if reg0 in REG and m not in ("cmp", "test"):
                        hold = hold - {REG[reg0]}
                        if REG[reg0] == 5:
                            frame = None
                first = first or frame
                a = nxt
        return False

    FRAMES, MOVES = {}, {}

    def moves_stack(self, a):
        """_chkstk / _alloca_probe: returns with esp lowered by eax"""
        if a not in self.MOVES:
            self.MOVES[a], at = False, a
            try:
                for _ in range(24):
                    ins = self.decode(at)
                    at += ins.size
                    if ins.mnemonic == "xchg" and any(o.type == X.X86_OP_REG and o.reg == X.X86_REG_ESP for o in ins.operands):
                        self.MOVES[a] = True
                    if ins.mnemonic in ("call", "ret", "retn") or ins.mnemonic == "jmp" and ins.operands[0].type != X.X86_OP_IMM:
                        break
                    if ins.mnemonic == "jmp":
                        at = ins.operands[0].imm & 0xFFFFFFFF
            except (Unsupported, ValueError, IndexError):
                pass
        return self.MOVES[a]

    def makes_frame(self, a):
        """a prologue helper of the C++ runtime: returns with ebp pointing into its caller's new frame"""
        if a not in self.FRAMES:
            made, at = False, a
            try:
                for _ in range(48):
                    ins = self.decode(at)
                    at += ins.size
                    ops = ins.operands
                    if ins.mnemonic in ("ret", "retn", "leave") or ins.mnemonic == "pop" and ops[0].reg == X.X86_REG_EBP or \
                            ins.mnemonic in JCC or ins.mnemonic == "call":
                        break
                    if ins.mnemonic in ("lea", "mov") and ops[0].type == X.X86_OP_REG and ops[0].reg == X.X86_REG_EBP:
                        made = True
                    if ins.mnemonic == "jmp":
                        if ops[0].type != X.X86_OP_IMM:
                            break
                        at = ops[0].imm & 0xFFFFFFFF
                self.FRAMES[a] = made and ins.mnemonic in ("ret", "retn")
            except (Unsupported, ValueError, IndexError):
                self.FRAMES[a] = False
        return self.FRAMES[a]

    @staticmethod
    def switches_stack(decoded):
        """longjmp and the C++ runtime's "continue at the catch block": loads esp from elsewhere, then jumps to a register"""
        loads = any(i.mnemonic in ("mov", "xchg") and i.operands[0].type == X.X86_OP_REG and i.operands[0].reg == X.X86_REG_ESP
                    and not (i.operands[1].type == X.X86_OP_REG and i.operands[1].reg == X.X86_REG_EBP) for i in decoded
                    if len(i.operands) == 2)
        jumps = any(i.mnemonic == "jmp" and i.operands[0].type != X.X86_OP_IMM for i in decoded)
        return loads and jumps


def flags_needed(info):
    """Which functions read their caller's flags (gets) and whose flags at return somebody reads (gives)."""
    gets = {s for s, i in info.items() if i["entry"][0]}
    gives = set()
    while True:
        n = len(gets) + len(gives)
        for s, i in info.items():
            _, goes, ret = i["entry"]
            if s not in gets and (goes & gets or ret and s in gives):
                gets.add(s)
            if s in gives:
                gives |= i["tails"]
            for t, walks in i["after"].items():
                if t not in gives and any(r or g & gets or e and s in gives for r, g, e in walks):
                    gives.add(t)
        if len(gets) + len(gives) == n:
            return gets, gives


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=DEFAULT_GAME)
    ap.add_argument("--analysis", default="private/analysis")
    ap.add_argument("--out", default="private/lifted")
    ap.add_argument("--only", help="comma-separated function addresses")
    ap.add_argument("--per-file", type=int, default=400)
    ap.add_argument("--exe", default="SSFIV.exe")
    ap.add_argument("--table", default="usf_table", help="symbol of the address table (one per module)")
    a = ap.parse_args()
    t0 = time.time()
    img = Image(os.path.join(a.game, a.exe))
    data = json.load(open(os.path.join(a.analysis, "functions.json")))
    starts = {f["start"] for f in data["functions"]}
    noreturn = set(data.get("noreturn", []))
    d = Descent(img)
    d.noreturn = noreturn
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    todo = sorted(starts)
    if a.only:
        todo = [int(x, 16) for x in a.only.split(",")]
    nexts = sorted(starts)
    import bisect
    os.makedirs(a.out, exist_ok=True)
    reasons, lifted, failed, chunks = collections.Counter(), 0, [], []
    kinds = collections.Counter()
    info, ordered, icalls = {}, 0, 0
    cur = []
    for s in todo:
        i = bisect.bisect_right(nexts, s)
        native = NATIVE.get(a.exe, {}).get(s)
        if native:
            cur.append("void %s(CPU *c);\nvoid %s(CPU *c) { %s(c); }\n" % (native, fname(s), native))
            lifted += 1
            if len(cur) >= a.per_file:
                chunks.append(cur)
                cur = []
            continue
        f = d.run(s, starts.__contains__, img.text_end)   # stop only AT other starts: a jump over a false start stays inside
        try:
            fl = FuncLifter(img, md, f, starts, noreturn)
            cur.append(fl.lift())
            lifted += 1
            ordered += fl.ordered
            info[s] = {"kind": fl.kind, "calls": fl.calls, "tails": fl.tails & starts, "drops": fl.drops_return, "at": (len(chunks), len(cur) - 1),
                       "entry": fl.entry, "after": fl.after}
            icalls += len(fl.icall_flags)
            if a.only:
                print("%08X %s%s" % (s, fl.kind or "plain", ", ends elsewhere" if fl.drops_return else ""))
            for why in fl.partial:
                reasons["(one instruction) " + why] += 1
        except (Unsupported, KeyError, IndexError, ValueError, TypeError, AttributeError) as e:
            why = str(e) if isinstance(e, Unsupported) else "lifter error: %s %s" % (type(e).__name__, e)
            reasons[why] += 1
            failed.append((s, why))
            cur.append("void %s(CPU *c) { usf_interp(c, %s); }   /* not lifted: %s */\n" % (
                fname(s), hexu(s), why.replace("*/", "")))
        if len(cur) >= a.per_file:
            chunks.append(cur)
            cur = []
    if cur:
        chunks.append(cur)
    # helpers that do not return to their caller (and what jumps to them), then every function that calls one: together
    # they run in the interpreter, which follows the stack like the CPU; the helpers are left out of the table
    called = set().union(*(i["calls"] for i in info.values())) if info else set()
    elsewhere = {s for s, i in info.items() if i["drops"] and s in called}     # not pieces that are only jumped to (epilogues)
    while True:
        more = {s for s, i in info.items() if s not in elsewhere and i["tails"] & elsewhere}
        if not more:
            break
        elsewhere |= more
    callers = {s for s, i in info.items() if s not in elsewhere and i["calls"] & elsewhere}
    for s in elsewhere | callers:
        ch, k = info[s]["at"]
        chunks[ch][k] = "void %s(CPU *c) { usf_interp(c, %s); }   /* %s */\n" % (
            fname(s), hexu(s), "does not return to its caller" if s in elsewhere else "calls a function that may not return here")
    for s, i in info.items():
        kinds["returns elsewhere" if s in elsewhere else "calls such a function" if s in callers else i["kind"] or "plain"] += 1
    if elsewhere:
        print("return elsewhere: " + " ".join("%08X" % s for s in sorted(elsewhere)[:60]))
    gets, gives = flags_needed(info)
    known = set(info)

    def mark(m):
        t = int(m.group(2), 16)
        if m.group(1) in "ie":
            on = t in gets or t not in known
        else:
            on = t in gives or t not in known
        return (" " + (SYNC_F if m.group(1) in "ir" else LOAD_F)) if on else ""
    pat = re.compile("@([iore])([0-9A-F]{8})@")
    chunks = [[pat.sub(mark, t) for t in ch] for ch in chunks]
    print("flags: %d functions read their caller's, %d return some that are read; %d indirect calls with flags read after" % (len(gets), len(gives), icalls))
    keep = {"lifted_%03d.c" % n for n in range(len(chunks))}
    for old in os.listdir(a.out):                  # files of a previous lift with more chunks would define twice
        if old.startswith("lifted_") and old[7:10].isdigit() and old.endswith(".c") and old not in keep:
            os.remove(os.path.join(a.out, old))
    for n, ch in enumerate(chunks):
        write_if_changed(os.path.join(a.out, "lifted_%03d.c" % n), HEADER + "\n".join(ch))
    with open(os.path.join(a.out, "lifted.h"), "w") as fh:
        fh.write("#pragma once\n#include \"usf/cpu.h\"\n" + "".join("void %s(CPU *c);\n" % fname(s) for s in sorted(starts)))
    with open(os.path.join(a.out, "lifted_table.c"), "w") as fh:
        fh.write('#include "lifted.h"\n#include "usf/table.h"\nconst USFEntry %s[] = {\n' % a.table)
        # not in the table: helpers that leave their caller, and pieces of functions that take more off the stack than they
        # put there (they are only jumped to; the interpreter runs them itself and sees where they return to)
        entries = sorted(starts - elsewhere - {s for s, i in info.items() if i["drops"]})
        fh.write("".join("    {%s, %s},\n" % (hexu(s), fname(s)) for s in entries))
        fh.write("};\nconst unsigned %s_count = %d;\n" % (a.table, len(entries)))
        print("table: %d entries of %d functions" % (len(entries), len(starts)))
    with open(os.path.join(a.out, "census.json"), "w") as fh:
        json.dump({"lifted": lifted, "failed": len(failed), "reasons": reasons.most_common(),
                   "failed_list": [[hex(s), w] for s, w in failed]}, fh, indent=1)
    total = lifted + len(failed)
    print("functions: %d, lifted %d (%.2f%%), stubs %d; %d files in %s; %.0f s" % (
        total, lifted, 100.0 * lifted / max(total, 1), len(failed), len(chunks), a.out, time.time() - t0))
    print("kinds: " + ", ".join("%s %d" % k for k in kinds.most_common()))
    print("with x86's memory order kept: %d" % ordered)
    print("not handled yet (functions):")
    for why, n in reasons.most_common(25):
        print("  %6d  %s" % (n, why))
    return 0


if __name__ == "__main__":
    sys.exit(main())
