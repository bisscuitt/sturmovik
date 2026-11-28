# Ghidra pre-script (Jython): pin DS = DGROUP for all code so DS-relative data refs resolve.
# MS C 5.x medium/large model keeps DS == DGROUP everywhere except inside a few runtime helpers.
# Arg: DGROUP segment as loaded in Ghidra (image seg + 0x1000), default 0x41d7.
# @category SU25
from ghidra.program.model.lang import RegisterValue
from java.math import BigInteger

args = getScriptArgs()
dgroup = int(args[0], 16) if args else 0x41d7
prog = currentProgram
ctx = prog.getProgramContext()
ds = ctx.getRegister("ds")
mem = prog.getMemory()
n = 0
for blk in mem.getBlocks():
    seg = blk.getStart().getSegment() if hasattr(blk.getStart(), "getSegment") else None
    if seg is not None and seg >= dgroup:
        continue  # data segments
    ctx.setValue(ds, blk.getStart(), blk.getEnd(), BigInteger.valueOf(dgroup))
    n += 1
print("SetDS: DS=%04x on %d blocks" % (dgroup, n))
