// Ghidra script: find references to target strings (or function names) and dump
// decompiled C pseudocode to an output file for clean-room PC port analysis.
// Usage args: <output_file> <query1> [query2 ...]
// Queries starting with "str:" search ASCII bytes in memory; "addr:0x..." decompiles a function at address;
// "fn:" searches function/namespace names (substring match).
// @category LegoBattles

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.symbol.Reference;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

public class DecompileRefs extends GhidraScript {

    private void collectFunctionsForAddress(Address target, Set<Function> out, StringBuilder log) {
        // 1. Direct Ghidra references (up to 2 hops for literal pools / string tables)
        Reference[] refs = getReferencesTo(target);
        for (Reference ref : refs) {
            Address from = ref.getFromAddress();
            Function fn = getFunctionContaining(from);
            if (fn != null) {
                out.add(fn);
                log.append("    XREF @ ").append(from).append(" -> ").append(fn.getName(true))
                   .append(" (").append(fn.getEntryPoint()).append(")\n");
            } else {
                // Second hop (e.g., pointer in data table -> code)
                for (Reference r2 : getReferencesTo(from)) {
                    Function fn2 = getFunctionContaining(r2.getFromAddress());
                    if (fn2 != null) {
                        out.add(fn2);
                        log.append("    XREF2 @ ").append(from).append(" -> ").append(r2.getFromAddress())
                           .append(" -> ").append(fn2.getName(true))
                           .append(" (").append(fn2.getEntryPoint()).append(")\n");
                    }
                }
            }
        }

        // 2. Fallback: scan ARM9_RAM for raw 32-bit little-endian pointers to `target`
        try {
            long val = target.getOffset();
            byte[] pat = new byte[] {
                (byte)(val & 0xFF),
                (byte)((val >> 8) & 0xFF),
                (byte)((val >> 16) & 0xFF),
                (byte)((val >> 24) & 0xFF)
            };
            Memory mem = currentProgram.getMemory();
            Address cur = currentProgram.getMinAddress();
            int hits = 0;
            while (cur != null && hits < 20) {
                Address found = mem.findBytes(cur, pat, null, true, monitor);
                if (found == null) break;
                hits++;
                Function fn = getFunctionContaining(found);
                if (fn != null) {
                    if (out.add(fn)) {
                        log.append("    POOLPTR @ ").append(found).append(" -> ").append(fn.getName(true))
                           .append(" (").append(fn.getEntryPoint()).append(")\n");
                    }
                } else {
                    for (Reference r2 : getReferencesTo(found)) {
                        Function fn2 = getFunctionContaining(r2.getFromAddress());
                        if (fn2 != null && out.add(fn2)) {
                            log.append("    DATAPTR @ ").append(found).append(" -> ").append(r2.getFromAddress())
                               .append(" -> ").append(fn2.getName(true))
                               .append(" (").append(fn2.getEntryPoint()).append(")\n");
                        }
                    }
                }
                cur = found.add(4);
            }
        } catch (Exception ignored) {
        }
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            printerr("Usage: DecompileRefs.java <out_file> <query1> [query2 ...]");
            return;
        }

        Path outPath = Paths.get(args[0]);
        Files.createDirectories(outPath.getParent());

        DecompInterface ifc = new DecompInterface();
        ifc.openProgram(currentProgram);

        StringBuilder report = new StringBuilder();
        Map<Address, Function> allFuncs = new LinkedHashMap<>();

        report.append("// =============================================================\n");
        report.append("// LEGO Battles ARM9 Decompiled Reference Dump\n");
        report.append("// =============================================================\n\n");

        Memory mem = currentProgram.getMemory();

        for (int i = 1; i < args.length; i++) {
            String q = args[i];
            report.append("// --- Query: ").append(q).append(" ---\n");
            Set<Function> foundFuncs = new LinkedHashSet<>();

            if (q.startsWith("addr:")) {
                Address a = toAddr(Long.decode(q.substring(5)));
                Function fn = getFunctionContaining(a);
                if (fn != null) {
                    foundFuncs.add(fn);
                    report.append("//   Matched function: ").append(fn.getName(true))
                          .append(" @ ").append(fn.getEntryPoint()).append("\n");
                }
            } else if (q.startsWith("fn:")) {
                String needle = q.substring(3).toLowerCase();
                FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
                while (it.hasNext()) {
                    Function fn = it.next();
                    if (fn.getName(true).toLowerCase().contains(needle)) {
                        foundFuncs.add(fn);
                        if (foundFuncs.size() >= 15) break;
                    }
                }
                report.append("//   Matched ").append(foundFuncs.size()).append(" function(s)\n");
            } else {
                String needle = q.startsWith("str:") ? q.substring(4) : q;
                byte[] pat = needle.getBytes(StandardCharsets.US_ASCII);
                Address cur = currentProgram.getMinAddress();
                int strHits = 0;
                while (cur != null && strHits < 10) {
                    Address hit = mem.findBytes(cur, pat, null, true, monitor);
                    if (hit == null) break;
                    strHits++;
                    report.append("//   String \"").append(needle).append("\" @ ").append(hit).append("\n");
                    // Also check start of null-terminated string (walk back up to 32 bytes if needle is a suffix)
                    Address strStart = hit;
                    for (int back = 0; back < 32; back++) {
                        Address prev = strStart.subtract(1);
                        if (!mem.contains(prev)) break;
                        byte b = mem.getByte(prev);
                        if (b == 0) break;
                        if (b < 0x20 || b > 0x7E) break;
                        strStart = prev;
                    }
                    collectFunctionsForAddress(hit, foundFuncs, report);
                    if (!strStart.equals(hit)) {
                        report.append("//   Full string start @ ").append(strStart).append("\n");
                        collectFunctionsForAddress(strStart, foundFuncs, report);
                    }
                    cur = hit.add(1);
                }
            }

            for (Function fn : foundFuncs) {
                allFuncs.put(fn.getEntryPoint(), fn);
            }
            report.append("\n");
        }

        report.append("// =============================================================\n");
        report.append("// Total unique functions to decompile: ").append(allFuncs.size()).append("\n");
        report.append("// =============================================================\n\n");

        int ok = 0;
        for (Function fn : allFuncs.values()) {
            report.append("// -------------------------------------------------------------\n");
            report.append("// Function: ").append(fn.getName(true))
                  .append(" @ 0x").append(fn.getEntryPoint().toString())
                  .append(" (size=").append(fn.getBody().getNumAddresses()).append(" B)\n");
            report.append("// -------------------------------------------------------------\n");
            DecompileResults res = ifc.decompileFunction(fn, 60, monitor);
            if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
                report.append(res.getDecompiledFunction().getC()).append("\n\n");
                ok++;
            } else {
                report.append("// [DECOMPILE FAILED: ")
                      .append(res != null ? res.getErrorMessage() : "null")
                      .append("]\n\n");
            }
        }

        ifc.dispose();
        Files.writeString(outPath, report.toString(), StandardCharsets.UTF_8);
        println("DecompileRefs: Decompiled " + ok + "/" + allFuncs.size() + " functions -> " + outPath.toAbsolutePath());
    }
}
