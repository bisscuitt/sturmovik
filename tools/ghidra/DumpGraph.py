# Ghidra headless post-script (Jython): dump call graph, DGROUP data refs and a flat disassembly.
# Usage: analyzeHeadless build/re/ghidra su25 -process SU25_UNP.EXE -noanalysis \
#          -scriptPath tools/ghidra -postScript DumpGraph.py build/re/decomp
# Writes calls.tsv (caller callee), dataref.tsv (func dgroup_offset kind), listing.txt.
# @category SU25
import os
from ghidra.util.task import ConsoleTaskMonitor

args = getScriptArgs()
outdir = args[0] if args else "decomp"
DG = 0x41d7
prog = currentProgram
listing = prog.getListing()
fm = prog.getFunctionManager()
refm = prog.getReferenceManager()
mon = ConsoleTaskMonitor()

calls = open(os.path.join(outdir, "calls.tsv"), "w")
drefs = open(os.path.join(outdir, "dataref.tsv"), "w")
for f in fm.getFunctions(True):
    for c in f.getCalledFunctions(mon):
        calls.write("%s\t%s\n" % (f.getEntryPoint(), c.getEntryPoint()))
    seen = set()
    for ins in listing.getInstructions(f.getBody(), True):
        for r in ins.getReferencesFrom():
            if not r.getReferenceType().isData():
                continue
            t = r.getToAddress()
            try:
                lin = t.getSegment() * 16 + t.getSegmentOffset()
            except Exception:
                continue
            off = lin - DG * 16
            if 0 <= off < 0x10000:
                k = (off, str(r.getReferenceType()))
                if k not in seen:
                    seen.add(k)
                    drefs.write("%s\t%04x\t%s\t%s\n" % (f.getEntryPoint(), off, r.getReferenceType(), ins.getAddress()))
calls.close()
drefs.close()

lst = open(os.path.join(outdir, "listing.txt"), "w")
cur = None
for ins in listing.getInstructions(True):
    f = fm.getFunctionContaining(ins.getAddress())
    if f is not None and f != cur:
        cur = f
        lst.write("\n;---- %s\n" % f.getName())
    lst.write("%s  %s\n" % (ins.getAddress(), ins))
lst.close()
print("DumpGraph: done")
