// Ghidra pre-script: configure Nintendo DS ARM9 memory map and entry point before auto-analysis.
// @category LegoBattles

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.lang.Register;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;

import java.math.BigInteger;

public class InitNdsArm9 extends GhidraScript {

    private void addRegionIfMissing(String name, long start, long length, boolean r, boolean w, boolean x) throws Exception {
        Memory mem = currentProgram.getMemory();
        Address addr = toAddr(start);
        if (mem.getBlock(addr) != null) {
            return;
        }
        MemoryBlock blk = mem.createUninitializedBlock(name, addr, length, false);
        blk.setRead(r);
        blk.setWrite(w);
        blk.setExecute(x);
    }

    @Override
    public void run() throws Exception {
        // 1. Add standard Nintendo DS ARM9 memory regions so global BSS & hardware register accesses resolve cleanly
        MemoryBlock mainBlk = currentProgram.getMemory().getBlock(toAddr(0x02000000L));
        if (mainBlk != null) {
            mainBlk.setRead(true);
            mainBlk.setWrite(true);
            mainBlk.setExecute(true);
            long bssStart = mainBlk.getEnd().getOffset() + 1;
            long mainRamEnd = 0x02400000L; // 4 MB Nintendo DS Main RAM
            if (bssStart < mainRamEnd) {
                addRegionIfMissing("MAIN_RAM_BSS_HEAP", bssStart, mainRamEnd - bssStart, true, true, true);
            }
        }

        addRegionIfMissing("ITCM",    0x01FF8000L, 0x00008000L, true, true, true);
        addRegionIfMissing("DTCM",    0x027E0000L, 0x00004000L, true, true, false);
        addRegionIfMissing("HW_IO",   0x04000000L, 0x00001000L, true, true, false);
        addRegionIfMissing("PAL_RAM", 0x05000000L, 0x00000800L, true, true, false);
        addRegionIfMissing("VRAM",    0x06000000L, 0x00A00000L, true, true, false);
        addRegionIfMissing("OAM",     0x07000000L, 0x00000800L, true, true, false);

        // 2. Mark Nintendo DS ARM9 entry point (0x02000800) in ARM mode (TMode = 0)
        Address entry = toAddr(0x02000800L);
        Register tmode = currentProgram.getProgramContext().getRegister("TMode");
        if (tmode != null) {
            currentProgram.getProgramContext().setValue(tmode, entry, entry, BigInteger.ZERO);
        }
        addEntryPoint(entry);
        createLabel(entry, "_start", true, SourceType.USER_DEFINED);
        disassemble(entry);
        createFunction(entry, "_start");

        println("InitNdsArm9: Configured DS memory regions and entry point _start @ 0x02000800.");
    }
}
