// Ghidra script: apply recovered C++ RTTI namespaces, typeinfo labels, vtables,
// and virtual method names from extracted/rtti_vtables.tsv.
// @category LegoBattles

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.PointerDataType;
import ghidra.program.model.lang.Register;
import ghidra.program.model.listing.CodeUnit;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Namespace;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.SymbolTable;

import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class ApplyRttiVtables extends GhidraScript {

    private Namespace getOrCreateNestedNamespace(String fullClassName) throws Exception {
        SymbolTable st = currentProgram.getSymbolTable();
        Namespace ns = currentProgram.getGlobalNamespace();
        String[] parts = fullClassName.split("::");
        for (int i = 0; i < parts.length; i++) {
            String part = parts[i].trim();
            if (part.isEmpty()) continue;
            if (i == parts.length - 1) {
                // Create final segment as a C++ Class namespace when possible
                Namespace existing = st.getNamespace(part, ns);
                if (existing != null) {
                    ns = existing;
                } else {
                    ns = st.createClass(ns, part, SourceType.USER_DEFINED);
                }
            } else {
                ns = st.getOrCreateNameSpace(ns, part, SourceType.USER_DEFINED);
            }
        }
        return ns;
    }

    private void setPointerAt(Address addr) {
        try {
            clearListing(addr, addr.add(3));
            createData(addr, PointerDataType.dataType);
        } catch (Exception ignored) {
            // Leave existing data intact if conflict
        }
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        Path tsvPath = (args.length > 0)
                ? Paths.get(args[0])
                : Paths.get("extracted", "rtti_vtables.tsv");

        if (!Files.exists(tsvPath)) {
            printerr("RTTI TSV not found: " + tsvPath.toAbsolutePath());
            return;
        }

        List<String> lines = Files.readAllLines(tsvPath, StandardCharsets.UTF_8);
        SymbolTable st = currentProgram.getSymbolTable();
        Register tmode = currentProgram.getProgramContext().getRegister("TMode");

        int classesLabeled = 0;
        int vtablesLabeled = 0;
        int vfuncsNamed = 0;
        int vfuncsCreated = 0;
        int vfuncsSharedInherited = 0;

        // Track already-named function addresses so inherited base methods keep their base class name
        Set<Long> namedFuncAddrs = new HashSet<>();

        for (int lineIdx = 1; lineIdx < lines.size(); lineIdx++) {
            String line = lines.get(lineIdx).trim();
            if (line.isEmpty()) continue;
            String[] cols = line.split("\t", -1);
            if (cols.length < 5) continue;

            String className = cols[0];
            String baseName = cols[1];
            long tiVal = Long.decode(cols[2]);
            long vtVal = Long.decode(cols[3]);
            String fnList = cols[4];

            Namespace clsNs = getOrCreateNestedNamespace(className);
            String plate = baseName.isEmpty()
                    ? ("class " + className)
                    : ("class " + className + " : public " + baseName);

            // 1. Label type_info struct
            if (tiVal != 0) {
                Address tiAddr = toAddr(tiVal);
                st.createLabel(tiAddr, "typeinfo", clsNs, SourceType.USER_DEFINED);
                setPlateComment(tiAddr, plate + " [RTTI type_info]");
                setPointerAt(tiAddr);
                setPointerAt(tiAddr.add(4));
                if (!baseName.isEmpty()) {
                    setPointerAt(tiAddr.add(8));
                }
                classesLabeled++;
            }

            // 2. Label vtable & virtual method slots
            if (vtVal != 0 && !fnList.isEmpty()) {
                Address vtAddr = toAddr(vtVal);
                st.createLabel(vtAddr, "vtable", clsNs, SourceType.USER_DEFINED);
                setPlateComment(vtAddr, plate + " [vtable]");
                // Also mark [vt - 4] as pointer to type_info
                setPointerAt(vtAddr.subtract(4));
                vtablesLabeled++;

                String[] fnTokens = fnList.split(",");
                for (int slot = 0; slot < fnTokens.length; slot++) {
                    String tok = fnTokens[slot].trim();
                    if (tok.isEmpty()) continue;
                    long rawFn = Long.decode(tok);
                    boolean isThumb = (rawFn & 1L) != 0;
                    long fnAddrVal = rawFn & ~1L;

                    // Create pointer entry in the vtable for clean XREFs
                    setPointerAt(vtAddr.add(slot * 4L));

                    Address fnAddr = toAddr(fnAddrVal);
                    if (currentProgram.getMemory().getBlock(fnAddr) == null) continue;

                    // Ensure disassembled in proper ARM/Thumb mode if not yet decoded
                    if (getInstructionAt(fnAddr) == null) {
                        if (tmode != null) {
                            try {
                                currentProgram.getProgramContext().setValue(
                                        tmode, fnAddr, fnAddr,
                                        isThumb ? BigInteger.ONE : BigInteger.ZERO);
                            } catch (Exception ignored) {
                            }
                        }
                        disassemble(fnAddr);
                    }

                    Function fn = getFunctionAt(fnAddr);
                    if (fn == null) {
                        fn = createFunction(fnAddr, null);
                        if (fn != null) {
                            vfuncsCreated++;
                        }
                    }

                    if (fn != null) {
                        if (!namedFuncAddrs.contains(fnAddrVal)) {
                            String vname = String.format("vfunc_%02d", slot);
                            try {
                                fn.setParentNamespace(clsNs);
                                fn.setName(vname, SourceType.USER_DEFINED);
                                namedFuncAddrs.add(fnAddrVal);
                                vfuncsNamed++;
                            } catch (Exception e) {
                                // Fallback if name collision within same class
                                try {
                                    fn.setName(String.format("vfunc_%02d_%08x", slot, fnAddrVal), SourceType.USER_DEFINED);
                                    namedFuncAddrs.add(fnAddrVal);
                                    vfuncsNamed++;
                                } catch (Exception ignored) {
                                }
                            }
                        } else {
                            vfuncsSharedInherited++;
                        }
                    }
                }
            }
        }

        println("ApplyRttiVtables complete!");
        println("  Classes / typeinfo labeled : " + classesLabeled);
        println("  Vtables labeled            : " + vtablesLabeled);
        println("  Virtual functions named    : " + vfuncsNamed + " (newly created: " + vfuncsCreated + ")");
        println("  Inherited/shared slots     : " + vfuncsSharedInherited);
    }
}
