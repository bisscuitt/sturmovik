# Ghidra headless post-script (Jython): apply names from docs/re/names.tsv.
# Usage: analyzeHeadless build/re/ghidra su25 -process SU25_UNP.EXE -noanalysis \
#          -scriptPath tools/ghidra -postScript ApplyNames.py docs/re/names.tsv
# TSV lines (no header, '#' comments allowed):
#   SSSS:OOOO <TAB> name [<TAB> comment]    function (created if Ghidra has none there)
#   DS:xxxx   <TAB> name [<TAB> comment]    DGROUP global (true DS offset, DGROUP = 0x41d7)
# Function comments go into the plate comment, global comments into an EOL comment.
# @category SU25
from ghidra.program.model.symbol import SourceType
from ghidra.app.cmd.disassemble import DisassembleCommand
from ghidra.app.cmd.function import CreateFunctionCmd
from ghidra.program.model.listing import CodeUnit

args = getScriptArgs()
path = args[0] if args else "docs/re/names.tsv"
DG = 0x41d7
prog = currentProgram
fm = prog.getFunctionManager()
st = prog.getSymbolTable()
listing = prog.getListing()
af = prog.getAddressFactory()


def ds_addr(off):
    # Ghidra may keep DGROUP data in a block starting at 41db; normalise via linear address.
    lin = DG * 16 + off
    for seg in (DG, DG + 4):
        o = lin - seg * 16
        if 0 <= o < 0x10000:
            a = af.getAddress("%04x:%04x" % (seg, o))
            if a is not None and prog.getMemory().contains(a):
                return a
    return af.getAddress("%04x:%04x" % (DG, off))


nf = ng = nc = bad = 0
for raw in open(path):
    line = raw.rstrip("\r\n")
    if not line.strip() or line.startswith("#"):
        continue
    parts = line.split("\t")
    if len(parts) < 2:
        continue
    where, name = parts[0].strip(), parts[1].strip()
    cmt = parts[2].strip() if len(parts) > 2 else ""
    try:
        if where.upper().startswith("DS:"):
            a = ds_addr(int(where[3:], 16))
            st.createLabel(a, name, SourceType.USER_DEFINED).setPrimary()
            if cmt:
                listing.setComment(a, CodeUnit.EOL_COMMENT, cmt)
            ng += 1
            continue
        s, o = where.split(":")
        a = af.getAddress("%04x:%04x" % (int(s, 16), int(o, 16)))
        f = fm.getFunctionAt(a)
        if f is None:
            if listing.getInstructionAt(a) is None:
                DisassembleCommand(a, None, True).applyTo(prog, monitor)
            CreateFunctionCmd(a).applyTo(prog, monitor)
            f = fm.getFunctionAt(a)
            nc += 1
        if f is None:
            print("ApplyNames: no function at %s (%s)" % (where, name))
            bad += 1
            continue
        f.setName(name, SourceType.USER_DEFINED)
        if cmt:
            f.setComment(cmt)
        nf += 1
    except Exception as e:
        print("ApplyNames: %s %s: %s" % (where, name, e))
        bad += 1
print("ApplyNames: %d functions (%d created), %d globals, %d failed" % (nf, nc, ng, bad))
