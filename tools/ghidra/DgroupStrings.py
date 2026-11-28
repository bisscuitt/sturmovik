# Ghidra post-analysis script (Jython): define C strings in DGROUP and link scalar operands to them.
# MS C pushes string pointers as immediates (push ds / push OFFSET), which Ghidra leaves as scalars.
# Arg: DGROUP segment as loaded (default 41d7).
# @category SU25
from ghidra.program.model.data import StringDataType
from ghidra.program.model.symbol import RefType, SourceType
from ghidra.program.model.scalar import Scalar
from java.lang import Throwable

args = getScriptArgs()
dgroup = int(args[0], 16) if args else 0x41d7
prog = currentProgram
mem = prog.getMemory()
listing = prog.getListing()
refm = prog.getReferenceManager()
space = prog.getAddressFactory().getDefaultAddressSpace()


def seg_addr(off):
    return space.getAddress("%04x:%04x" % (dgroup, off))


def printable(b):
    return b in (9, 10, 13) or 32 <= b < 127 or b >= 0xA0


# 1) scan DGROUP (64K) for NUL-terminated strings
strings = {}
off = 0
blob = []
while off < 0x10000:
    try:
        b = mem.getByte(seg_addr(off)) & 0xFF
    except (Exception, Throwable):
        break
    blob.append(b)
    off += 1
n = len(blob)
i = 0
created = 0
while i < n:
    j = i
    while j < n and printable(blob[j]):
        j += 1
    if j < n and blob[j] == 0 and j - i >= 3 and (i == 0 or blob[i - 1] == 0 or not printable(blob[i - 1])):
        a = seg_addr(i)
        strings[i] = j - i
        try:
            if listing.getDataAt(a) is None or not listing.getDataAt(a).isDefined():
                listing.clearCodeUnits(a, seg_addr(j), False)
                listing.createData(a, StringDataType(), j - i + 1)
                created += 1
        except (Exception, Throwable):
            pass
        i = j + 1
    else:
        i = max(j, i + 1)

# 2) link immediate operands equal to a string start
linked = 0
it = listing.getInstructions(True)
while it.hasNext():
    ins = it.next()
    if ins.getAddress().getSegment() >= dgroup:
        continue
    for op in range(ins.getNumOperands()):
        for o in ins.getOpObjects(op):
            if isinstance(o, Scalar):
                v = o.getUnsignedValue() & 0xFFFF
                if v in strings and v >= 0x10:
                    refm.addMemoryReference(ins.getAddress(), seg_addr(v), RefType.DATA, SourceType.ANALYSIS, op)
                    linked += 1
print("DgroupStrings: %d strings (%d newly defined), %d operand refs" % (len(strings), created, linked))
