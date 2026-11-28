# Ghidra headless post-script (Jython): dump every function's decompilation plus an index.
# Usage: analyzeHeadless build/re/ghidra su25 -process SU25_UNP.EXE -noanalysis \
#          -scriptPath tools/ghidra -postScript ExportDecomp.py build/re/decomp
# @category SU25
import os
from ghidra.app.decompiler import DecompInterface, DecompileOptions
from ghidra.util.task import ConsoleTaskMonitor

args = getScriptArgs()
outdir = args[0] if args else "decomp"
if not os.path.isdir(outdir):
    os.makedirs(outdir)

prog = currentProgram
listing = prog.getListing()
fm = prog.getFunctionManager()
refm = prog.getReferenceManager()
mon = ConsoleTaskMonitor()

di = DecompInterface()
di.setOptions(DecompileOptions())
di.openProgram(prog)

index = open(os.path.join(outdir, "functions.tsv"), "w")
index.write("entry\tname\tsize\tcallers\tcallees\tstrings\n")
allc = open(os.path.join(outdir, "all.c"), "w")

for f in fm.getFunctions(True):
    body = f.getBody()
    callers = len(f.getCallingFunctions(mon))
    callees = len(f.getCalledFunctions(mon))
    strs = []
    for rng in body:
        a = rng.getMinAddress()
        while a is not None and a.compareTo(rng.getMaxAddress()) <= 0:
            for r in refm.getReferencesFrom(a):
                d = listing.getDataAt(r.getToAddress())
                if d is not None and d.hasStringValue():
                    s = d.getValue()
                    if s and len(strs) < 4:
                        strs.append(unicode(s).encode("ascii", "replace").replace("\t", " ").replace("\n", " ")[:40])
            a = a.next()
    index.write("%s\t%s\t%d\t%d\t%d\t%s\n" % (f.getEntryPoint(), f.getName(), body.getNumAddresses(),
                                              callers, callees, " | ".join(strs)))
    res = di.decompileFunction(f, 60, mon)
    allc.write("\n/* ==== %s @ %s  size=%d ==== */\n" % (f.getName(), f.getEntryPoint(), body.getNumAddresses()))
    if res and res.decompileCompleted():
        allc.write(unicode(res.getDecompiledFunction().getC()).encode("utf-8"))
    else:
        allc.write("/* decompile failed: %s */\n" % (res.getErrorMessage() if res else "?"))

index.close()
allc.close()
print("ExportDecomp: wrote %s" % outdir)
