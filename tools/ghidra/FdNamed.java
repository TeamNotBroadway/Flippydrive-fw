// Verify the release bytes loaded at each runtime address and apply the verified symbol map.
// Arguments: directory with regions.tsv and symbols.tsv, written by tools/analyze_named.py.
// @category FlippyDrive

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.data.ArrayDataType;
import ghidra.program.model.data.ByteDataType;
import ghidra.program.model.listing.FlowOverride;
import ghidra.program.model.listing.Function;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;
import java.math.BigInteger;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.HexFormat;
import java.util.List;

public class FdNamed extends GhidraScript {
    // Analysis can discover branch destinations inside a library routine as separate
    // functions. Keep them in the project, but avoid decompiling the same library many times.
    private void finish(List<String> rows) throws Exception {
        AddressSet libraries = new AddressSet();
        for (String row : rows) {
            String[] fields = row.split("\t");
            Address a = toAddr(Long.decode(fields[0]));
            int bytes = Integer.parseInt(fields[4]);
            if (fields[2].equals("lib") && bytes > 0) {
                libraries.addRange(a, a.add(bytes - 1));
            }
            if (!fields[2].equals("label")) {
                Function f = getFunctionAt(a);
                if (f == null || !fields[1].equals(f.getName())) {
                    throw new IllegalStateException("Missing named function " + fields[1] + " at " + a);
                }
            }
        }
        for (Function f : currentProgram.getFunctionManager().getFunctions(libraries, true)) {
            f.addTag("LIB");
        }
        println("FdNamed: checked functions after analysis");
    }

    private void gameCubeSetup(List<String> rows) throws Exception {
        // Polling a device register really can return a different value on the next read.
        MemoryBlock io = currentProgram.getMemory().createUninitializedBlock(
            "GC_MMIO", toAddr(0xcc000000L), 0x10000, false);
        io.setPermissions(true, true, false);
        io.setVolatile(true);

        // libogc crt0 initializes the EABI small data pointers before the application.
        var context = currentProgram.getProgramContext();
        for (String row : rows) {
            String[] fields = row.split("\t");
            String reg = switch (fields[1]) {
                case "_SDA_BASE_" -> "r13";
                case "_SDA2_BASE_" -> "r2";
                default -> null;
            };
            if (reg == null) continue;
            for (MemoryBlock block : currentProgram.getMemory().getBlocks()) {
                if (block.isExecute()) {
                    context.setValue(context.getRegister(reg), block.getStart(), block.getEnd(),
                        BigInteger.valueOf(Long.decode(fields[0])));
                }
            }
        }
    }

    @Override
    public void run() throws Exception {
        Path dir = Path.of(getScriptArgs()[0]);
        List<String> rows = Files.readAllLines(dir.resolve("symbols.tsv"));
        if (getScriptArgs().length == 2 && getScriptArgs()[1].equals("finish")) {
            finish(rows);
            Path sources = dir.resolve("sources.tsv");
            if (Files.exists(sources)) {
                for (String row : Files.readAllLines(sources)) {
                    String[] fields = row.split("\t");
                    Function f = getFunctionAt(toAddr(Long.decode(fields[0])));
                    f.setComment("Matching build source: " + fields[1]);
                }
            }
            return;
        }
        if (currentProgram.getLanguage().isBigEndian()) {
            gameCubeSetup(rows);
            if (currentProgram.getName().equals("gc-swiss-inner.elf")) {
                setAnalysisOption(currentProgram,
                    "Decompiler Switch Analysis.Analysis Decompiler Timeout (sec)", "8");
                // The 48 assembly fragments end in a data word giving the length.
                // Stop disassembly at that word even when a fragment falls through.
                for (String row : rows) {
                    String[] fields = row.split("\t");
                    long pc = Long.decode(fields[0]);
                    if (pc >= 0x80003280L && pc < 0x800045b0L && fields[1].endsWith("_length")) {
                        createDWord(toAddr(pc));
                    }
                }
            }
        } else {
            // The heuristic clears valid adjacent Thumb functions after calls to
            // SDK panic routines. Retain the known noreturn list and explicit flags.
            setAnalysisOption(currentProgram, "Non-Returning Functions - Discovered", "false");
        }
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        for (String row : Files.readAllLines(dir.resolve("regions.tsv"))) {
            String[] fields = row.split("\t");
            Address a = toAddr(Long.decode(fields[0]));
            int size = Integer.parseInt(fields[1]);
            byte[] bytes = new byte[size];
            if (currentProgram.getMemory().getBytes(a, bytes) != size ||
                    !HexFormat.of().formatHex(sha.digest(bytes)).equals(fields[2])) {
                throw new IllegalStateException("Release memory mismatch at " + a);
            }
            // The flash copies and the embedded disc are data. Only disassemble the
            // code copied by crt0 at its actual execution address in SRAM.
            if (fields[3].equals("blob")) {
                createData(a, new ArrayDataType(ByteDataType.dataType, size, 1));
            }
            if (fields[3].equals("ram-code")) {
                var memory = currentProgram.getMemory();
                MemoryBlock block = memory.getBlock(a);
                if (size < block.getSize()) {
                    memory.split(block, a.add(size));
                    memory.getBlock(a.add(size)).setExecute(false);
                }
                memory.getBlock(a).setWrite(false);
            }
        }

        Path branches = dir.resolve("branches.tsv");
        if (Files.exists(branches)) {
            for (String row : Files.readAllLines(branches)) {
                String[] pair = row.split("\t");
                Address pc = toAddr(Long.decode(pair[0]));
                Address target = toAddr(Long.decode(pair[1]));
                if (getInstructionAt(pc) == null) disassemble(pc);
                var ins = getInstructionAt(pc);
                if (ins == null || !ins.getMnemonicString().equalsIgnoreCase("bl") ||
                        ins.getFlows().length != 1 || !target.equals(ins.getFlows()[0])) {
                    throw new IllegalStateException("Unexpected Thumb branch at " + pc);
                }
                ins.setFlowOverride(FlowOverride.BRANCH);
            }
        }

        int named = 0, labels = 0;
        for (String row : rows) {
            monitor.checkCancelled();
            String[] fields = row.split("\t");
            Address a = toAddr(Long.decode(fields[0]));
            String name = fields[1], kind = fields[2];
            if (kind.equals("label")) {
                createLabel(a, name, false, SourceType.IMPORTED);
                labels++;
                continue;
            }
            Function f = getFunctionAt(a);
            if (f == null) {
                disassemble(a);
                f = createFunction(a, name);
            }
            if (f == null) {
                // Some assembly symbols are shared tails or alternate entry points.
                // Keep their labels. The caller checks every required function after analysis.
                createLabel(a, name, true, SourceType.IMPORTED);
                labels++;
                continue;
            }
            f.setName(name, SourceType.IMPORTED);
            // Both are declared noreturn in the recovered bootloader. Otherwise the
            // decompiler follows the call to launch_app into boot_direct's literal pool.
            if (name.equals("launch_app") || name.equals("usb_uart_bridge")) f.setNoReturn(true);
            if (kind.equals("lib") || kind.equals("thunk")) f.addTag("LIB");
            if (kind.equals("app")) f.removeTag("LIB");
            named++;
        }
        for (String row : rows) {
            String[] fields = row.split("\t");
            if (!fields[2].equals("thunk")) continue;
            Address a = toAddr(Long.decode(fields[0]));
            Function stub = getFunctionAt(a);
            Function target = getFunctionAt(toAddr(getInt(a.add(12)) & ~1L));
            if (stub != null && target != null) stub.setThunkedFunction(target);
        }
        println("FdNamed: verified release memory, named " + named + " functions, " + labels + " labels");
    }
}
