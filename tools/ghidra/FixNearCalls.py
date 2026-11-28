# Ghidra headless post-script (Jython): repair near CALL/JMP targets that cross a 64 KB linear boundary.
# Usage: analyzeHeadless build/re/ghidra su25 -process SU25_UNP.EXE -noanalysis \
#          -scriptPath tools/ghidra -postScript FixNearCalls.py
#
# Ghidra 11.0.3's x86 real-mode SLEIGH computes a near (rel8/rel16) target as
#   (inst_linear & 0xF0000) | ((inst_next_linear + rel) & 0xFFFF)
# instead of CS*16 + ((ip_next + rel) & 0xFFFF). Inside a segment that straddles a 64 KB linear
# boundary (here 1ec0 crosses 0x20000 and 2f5e crosses 0x30000) such calls land 64 KB away, so the
# real callees were never disassembled and bogus functions were created at the wrong targets
# (e.g. 2f5e:0d6f showed up as FUN_1ec0_174f, 2f5e:0002 as FUN_3f4f_00f2).
# This script adds CALL/JUMP override references to the correct targets, disassembles and creates the
# real callees, removes bogus functions that nothing else references, and iterates until stable.
# @category SU25
from ghidra.program.model.symbol import RefType, SourceType
from ghidra.app.cmd.disassemble import DisassembleCommand
from ghidra.app.cmd.function import CreateFunctionCmd

prog = currentProgram
mem = prog.getMemory()
listing = prog.getListing()
refm = prog.getReferenceManager()
fm = prog.getFunctionManager()
af = prog.getAddressFactory()


def lin(a):
    return a.getSegment() * 16 + a.getSegmentOffset()


def mk(seg, off):
    return af.getAddress("%04x:%04x" % (seg, off & 0xFFFF))


fixed_sites = set()
bogus = set()
created = 0
for it in range(10):
    changes = 0
    for blk in mem.getBlocks():
        if not blk.getName().startswith("CODE") or not hasattr(blk.getStart(), "getSegment"):
            continue
        seg = blk.getStart().getSegment()
        base = seg * 16
        lo, hi = lin(blk.getStart()), lin(blk.getEnd())
        for ins in listing.getInstructions(blk.getStart(), True):
            if lin(ins.getAddress()) > hi:
                break
            ft = ins.getFlowType()
            if not (ft.isCall() or ft.isJump()):
                continue
            if ft.isComputed():
                # switch tables: Ghidra also read the table from the wrong 64 KB page, so the flows
                # are garbage; leave them (decompiles of such switches in 2f5e are unreliable).
                continue
            mn = ins.getMnemonicString().upper()
            if mn.startswith("CALLF") or mn.startswith("JMPF"):
                continue
            ia = ins.getAddress()
            if str(ia) in fixed_sites:
                continue
            for tgt in ins.getFlows():
                tl = lin(tgt)
                if lo <= tl <= hi:
                    continue
                nxt = lin(ia) + ins.getLength()
                rel = (tl - nxt) & 0xFFFF
                off = ((nxt - base) + rel) & 0xFFFF
                good = mk(seg, off)
                if not (lo <= lin(good) <= hi) or lin(good) == tl:
                    continue
                for r in refm.getReferencesFrom(ia):
                    if lin(r.getToAddress()) == tl:
                        refm.delete(r)
                bogus.add(tgt)
                if ft.isCall():
                    rt = RefType.CALL_OVERRIDE_UNCONDITIONAL
                elif ft.isConditional():
                    rt = RefType.CONDITIONAL_JUMP
                else:
                    rt = RefType.JUMP_OVERRIDE_UNCONDITIONAL
                ref = refm.addMemoryReference(ia, good, rt, SourceType.USER_DEFINED, 0)
                refm.setPrimary(ref, True)
                if listing.getInstructionAt(good) is None:
                    DisassembleCommand(good, None, True).applyTo(prog, monitor)
                if ft.isCall() and fm.getFunctionAt(good) is None:
                    CreateFunctionCmd(good).applyTo(prog, monitor)
                    created += 1
                fixed_sites.add(str(ia))
                print("FixNearCalls: %s %s -> %s (was %s)" % (ia, mn, good, tgt))
                changes += 1
    if changes == 0:
        break

removed = 0
# Far data segments 3ab9..41d6 (trig tables, damage strings, built-in models) are not code; Ghidra
# disassembled parts of them by following far pointers. Clear them.
cleared = 0
for blk in mem.getBlocks():
    if not hasattr(blk.getStart(), "getSegment"):
        continue
    seg = blk.getStart().getSegment()
    if 0x3AB9 <= seg < 0x41D7:
        for f in list(fm.getFunctions(blk.getStart(), True)):
            if f.getEntryPoint().compareTo(blk.getEnd()) > 0:
                break
            print("FixNearCalls: removing data-segment function %s" % f.getName())
            fm.removeFunction(f.getEntryPoint())
            removed += 1
        listing.clearCodeUnits(blk.getStart(), blk.getEnd(), False)
        cleared += 1
print("FixNearCalls: cleared %d far-data blocks" % cleared)
for t in bogus:
    f = fm.getFunctionAt(t)
    if f is None:
        continue
    live = [r for r in refm.getReferencesTo(t) if not r.getReferenceType().isFallthrough()]
    if not live:
        print("FixNearCalls: removing bogus function %s at %s" % (f.getName(), t))
        fm.removeFunction(t)
        removed += 1
print("FixNearCalls: %d sites fixed, %d functions created, %d bogus functions removed" % (len(fixed_sites), created, removed))
