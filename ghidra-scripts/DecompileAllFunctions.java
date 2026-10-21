// Decompile every function in the current program and write each result
// to its own C file, with an index of address -> file.
//
// Optionally applies an analyst-supplied rename map (JSON) first, so that
// functions recovered from RTTI/vtables get their real class names.
//
// @category Bounce

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.symbol.SourceType;
import ghidra.util.task.ConsoleTaskMonitor;

import java.io.File;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Map;

public class DecompileAllFunctions extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            println("usage: DecompileAllFunctions <output-dir> [renames.json]");
            return;
        }
        Path outDir = Paths.get(args[0]);
        Files.createDirectories(outDir);

        Map<Long, String> renames = new HashMap<>();
        if (args.length > 1) {
            Path rp = Paths.get(args[1]);
            if (Files.exists(rp)) {
                String body = new String(Files.readAllBytes(rp),
                        StandardCharsets.UTF_8);
                renames = parseRenames(body);
                println("loaded " + renames.size() + " rename entries");
            }
        }

        // Apply the analyst rename map.
        int renamed = 0;
        for (Map.Entry<Long, String> e : renames.entrySet()) {
            var addr = currentProgram.getAddressFactory()
                    .getDefaultAddressSpace().getAddress(e.getKey());
            if (addr == null) {
                continue;
            }
            Function f = currentProgram.getFunctionManager()
                    .getFunctionAt(addr);
            if (f != null) {
                try {
                    f.setName(e.getValue(), SourceType.USER_DEFINED);
                    renamed++;
                }
                catch (Exception ex) {
                    println("rename failed at " + addr + ": " + ex.getMessage());
                }
            }
            else {
                try {
                    currentProgram.getSymbolTable().createLabel(addr,
                            e.getValue(), SourceType.USER_DEFINED);
                    renamed++;
                }
                catch (Exception ex) {
                    // duplicate label: ignore
                }
            }
        }
        println("applied " + renamed + " renames");

        DecompInterface ifc = new DecompInterface();
        DecompileOptions options = new DecompileOptions();
        ifc.setOptions(options);
        ifc.toggleCCode(true);
        ifc.toggleSyntaxTree(true);
        ifc.setSimplificationStyle("decompile");
        if (!ifc.openProgram(currentProgram)) {
            println("failed to open program for decompilation");
            return;
        }

        PrintWriter index = new PrintWriter(
                Files.newBufferedWriter(outDir.resolve("INDEX.tsv"),
                        StandardCharsets.UTF_8));
        index.println("address\tname\tsize\tfile\tskipped\tcalls");

        int count = 0;
        int skipped = 0;
        FunctionIterator funcs = currentProgram.getFunctionManager()
                .getFunctions(true);
        while (funcs.hasNext() && !monitor.isCancelled()) {
            Function f = funcs.next();
            String addr = f.getEntryPoint().toString();
            String fname = f.getName();
            String safeName = fname.replaceAll("[^A-Za-z0-9_.]", "_");
            String fileName = addr + "_" + safeName + ".c";

            DecompileResults res = ifc.decompileFunction(f, 120,
                    new ConsoleTaskMonitor());
            String body = null;
            if (res != null && res.decompileCompleted()
                    && res.getDecompiledFunction() != null) {
                body = res.getDecompiledFunction().getC();
            }
            if (body == null || body.trim().isEmpty()) {
                skipped++;
                index.println(addr + "\t" + fname + "\t"
                        + f.getBody().getNumAddresses() + "\t\tYES\t");
                continue;
            }

            Files.write(outDir.resolve(fileName), body.getBytes(StandardCharsets.UTF_8));
            int nCalls = countCalls(body);
            index.println(addr + "\t" + fname + "\t"
                    + f.getBody().getNumAddresses() + "\t" + fileName
                    + "\tNO\t" + nCalls);
            count++;
            if ((count % 200) == 0) {
                println("decompiled " + count + " functions...");
            }
        }
        index.close();
        ifc.dispose();
        println("DONE: wrote " + count + " functions, skipped " + skipped);
    }

    private int countCalls(String body) {
        int n = 0;
        for (String line : body.split("\n")) {
            if (line.contains("(") && !line.trim().startsWith("//")) {
                n++;
            }
        }
        return n;
    }

    // Minimal JSON reader for {"renames": {"0xADDR": "name", ...}}
    private Map<Long, String> parseRenames(String body) {
        Map<Long, String> out = new HashMap<>();
        int idx = body.indexOf("\"renames\"");
        if (idx < 0) {
            return out;
        }
        int open = body.indexOf('{', idx);
        if (open < 0) {
            return out;
        }
        int depth = 0;
        int end = -1;
        for (int i = open; i < body.length(); i++) {
            char c = body.charAt(i);
            if (c == '{') {
                depth++;
            }
            else if (c == '}') {
                depth--;
                if (depth == 0) {
                    end = i;
                    break;
                }
            }
        }
        if (end < 0) {
            return out;
        }
        String obj = body.substring(open + 1, end);
        int i = 0;
        while (i < obj.length()) {
            int k1 = obj.indexOf('"', i);
            if (k1 < 0) {
                break;
            }
            int k2 = obj.indexOf('"', k1 + 1);
            if (k2 < 0) {
                break;
            }
            String key = obj.substring(k1 + 1, k2);
            int colon = obj.indexOf(':', k2);
            if (colon < 0) {
                break;
            }
            int v1 = obj.indexOf('"', colon);
            int v2 = obj.indexOf('"', v1 + 1);
            if (v1 < 0 || v2 < 0) {
                break;
            }
            String val = obj.substring(v1 + 1, v2);
            try {
                String hex = key.startsWith("0x") ? key.substring(2) : key;
                out.put(Long.parseUnsignedLong(hex, 16), val);
            }
            catch (NumberFormatException ignored) {
                // not an address entry
            }
            i = v2 + 1;
        }
        return out;
    }
}
