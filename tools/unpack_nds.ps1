param(
    [string]$RomPath = "LEGO Battles (USA) (En,Fr,Es).nds",
    [string]$OutDir = "extracted"
)

$ErrorActionPreference = "Stop"

$csharp = @"
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class NdsUnpacker
{
    public static void Unpack(string romPath, string outDir)
    {
        byte[] rom = File.ReadAllBytes(romPath);
        Directory.CreateDirectory(outDir);

        string title = Encoding.ASCII.GetString(rom, 0x00, 12).TrimEnd('\0');
        string code = Encoding.ASCII.GetString(rom, 0x0C, 4);
        string maker = Encoding.ASCII.GetString(rom, 0x10, 2);

        uint arm9Rom = BitConverter.ToUInt32(rom, 0x20);
        uint arm9Entry = BitConverter.ToUInt32(rom, 0x24);
        uint arm9Ram = BitConverter.ToUInt32(rom, 0x28);
        uint arm9Size = BitConverter.ToUInt32(rom, 0x2C);

        uint arm7Rom = BitConverter.ToUInt32(rom, 0x30);
        uint arm7Entry = BitConverter.ToUInt32(rom, 0x34);
        uint arm7Ram = BitConverter.ToUInt32(rom, 0x38);
        uint arm7Size = BitConverter.ToUInt32(rom, 0x3C);

        uint fntOff = BitConverter.ToUInt32(rom, 0x40);
        uint fntSize = BitConverter.ToUInt32(rom, 0x44);
        uint fatOff = BitConverter.ToUInt32(rom, 0x48);
        uint fatSize = BitConverter.ToUInt32(rom, 0x4C);

        uint ov9Off = BitConverter.ToUInt32(rom, 0x50);
        uint ov9Size = BitConverter.ToUInt32(rom, 0x54);
        uint ov7Off = BitConverter.ToUInt32(rom, 0x58);
        uint ov7Size = BitConverter.ToUInt32(rom, 0x5C);

        // Save header & binaries
        string binDir = Path.Combine(outDir, "bin");
        Directory.CreateDirectory(binDir);
        WriteSlice(rom, 0, 0x4000, Path.Combine(binDir, "header.bin"));
        WriteSlice(rom, (int)arm9Rom, (int)arm9Size, Path.Combine(binDir, "arm9.bin"));
        WriteSlice(rom, (int)arm7Rom, (int)arm7Size, Path.Combine(binDir, "arm7.bin"));
        if (ov9Size > 0) WriteSlice(rom, (int)ov9Off, (int)ov9Size, Path.Combine(binDir, "arm9_ovt.bin"));
        if (ov7Size > 0) WriteSlice(rom, (int)ov7Off, (int)ov7Size, Path.Combine(binDir, "arm7_ovt.bin"));

        // Parse FAT
        int fatCount = (int)(fatSize / 8);
        uint[] fatStart = new uint[fatCount];
        uint[] fatEnd = new uint[fatCount];
        for (int i = 0; i < fatCount; i++)
        {
            fatStart[i] = BitConverter.ToUInt32(rom, (int)fatOff + i * 8);
            fatEnd[i] = BitConverter.ToUInt32(rom, (int)fatOff + i * 8 + 4);
        }

        // Extract ARM9 overlays
        string ov9Dir = Path.Combine(outDir, "overlays9");
        Directory.CreateDirectory(ov9Dir);
        int ov9Count = (int)(ov9Size / 32);
        var ovReport = new StringBuilder();
        ovReport.AppendLine("id,ram_addr,ram_size,bss_size,static_init_start,static_init_end,file_id,compressed_size,flags,rom_start,rom_size");
        for (int i = 0; i < ov9Count; i++)
        {
            int o = (int)ov9Off + i * 32;
            uint ovId = BitConverter.ToUInt32(rom, o + 0);
            uint ramAddr = BitConverter.ToUInt32(rom, o + 4);
            uint ramSize = BitConverter.ToUInt32(rom, o + 8);
            uint bssSize = BitConverter.ToUInt32(rom, o + 12);
            uint sinitStart = BitConverter.ToUInt32(rom, o + 16);
            uint sinitEnd = BitConverter.ToUInt32(rom, o + 20);
            uint fileId = BitConverter.ToUInt32(rom, o + 24);
            uint compAndFlags = BitConverter.ToUInt32(rom, o + 28);
            uint compSize = compAndFlags & 0x00FFFFFF;
            uint flags = (compAndFlags >> 24) & 0xFF;

            uint fStart = fatStart[fileId];
            uint fSize = fatEnd[fileId] - fStart;
            ovReport.AppendLine(string.Format("{0},0x{1:X8},0x{2:X},0x{3:X},0x{4:X8},0x{5:X8},{6},0x{7:X},0x{8:X2},0x{9:X},0x{10:X}",
                ovId, ramAddr, ramSize, bssSize, sinitStart, sinitEnd, fileId, compSize, flags, fStart, fSize));

            string ovFile = Path.Combine(ov9Dir, string.Format("overlay9_{0:D4}.bin", ovId));
            WriteSlice(rom, (int)fStart, (int)fSize, ovFile);
        }
        File.WriteAllText(Path.Combine(outDir, "overlays9.csv"), ovReport.ToString());

        // Parse FNT and extract NitroFS
        string fsDir = Path.Combine(outDir, "nitrofs");
        Directory.CreateDirectory(fsDir);

        int dirCount = BitConverter.ToUInt16(rom, (int)fntOff + 6);
        string[] dirPaths = new string[dirCount];
        dirPaths[0] = "";

        // First pass: resolve all directory names via BFS/DFS from root (0xF000)
        var queue = new Queue<int>();
        queue.Enqueue(0);
        var filesList = new List<Tuple<int, string, uint, uint>>();

        while (queue.Count > 0)
        {
            int dirIdx = queue.Dequeue();
            int mainEntry = (int)fntOff + dirIdx * 8;
            uint subOff = BitConverter.ToUInt32(rom, mainEntry + 0);
            ushort firstFileId = BitConverter.ToUInt16(rom, mainEntry + 4);

            int pos = (int)(fntOff + subOff);
            int curFileId = firstFileId;

            while (true)
            {
                byte typeLen = rom[pos++];
                if (typeLen == 0) break;

                bool isDir = (typeLen & 0x80) != 0;
                int nameLen = typeLen & 0x7F;
                string name = Encoding.ASCII.GetString(rom, pos, nameLen);
                pos += nameLen;

                string relPath = string.IsNullOrEmpty(dirPaths[dirIdx]) ? name : Path.Combine(dirPaths[dirIdx], name);

                if (isDir)
                {
                    ushort subDirId = BitConverter.ToUInt16(rom, pos);
                    pos += 2;
                    int subIdx = subDirId - 0xF000;
                    if (subIdx >= 0 && subIdx < dirCount)
                    {
                        dirPaths[subIdx] = relPath;
                        queue.Enqueue(subIdx);
                    }
                }
                else
                {
                    uint fStart = fatStart[curFileId];
                    uint fSize = fatEnd[curFileId] - fStart;
                    filesList.Add(Tuple.Create(curFileId, relPath, fStart, fSize));
                    string dest = Path.Combine(fsDir, relPath);
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    WriteSlice(rom, (int)fStart, (int)fSize, dest);
                    curFileId++;
                }
            }
        }

        // Write file manifest CSV
        var manifest = new StringBuilder();
        manifest.AppendLine("file_id,path,rom_offset,size,magic");
        foreach (var item in filesList)
        {
            string magic = GetMagic(rom, (int)item.Item3, (int)item.Item4);
            manifest.AppendLine(string.Format("{0},\"{1}\",0x{2:X},{3},\"{4}\"",
                item.Item1, item.Item2.Replace("\\", "/"), item.Item3, item.Item4, magic));
        }
        File.WriteAllText(Path.Combine(outDir, "nitrofs_manifest.csv"), manifest.ToString());

        Console.WriteLine("Unpacked ROM: " + title + " (" + code + "/" + maker + ")");
        Console.WriteLine("ARM9 overlays extracted: " + ov9Count);
        Console.WriteLine("NitroFS directories: " + dirCount + ", files extracted: " + filesList.Count);
        Console.WriteLine("FAT total entries: " + fatCount + " (overlays + nitrofs = " + (ov9Count + filesList.Count) + ")");
    }

    private static void WriteSlice(byte[] src, int offset, int length, string destPath)
    {
        using (var fs = new FileStream(destPath, FileMode.Create, FileAccess.Write))
        {
            if (length > 0) fs.Write(src, offset, length);
        }
    }

    private static string GetMagic(byte[] rom, int offset, int length)
    {
        int n = Math.Min(4, length);
        if (n == 0) return "";
        bool printable = true;
        for (int i = 0; i < n; i++)
        {
            byte b = rom[offset + i];
            if (b < 0x20 || b > 0x7E) { printable = false; break; }
        }
        if (printable) return Encoding.ASCII.GetString(rom, offset, n).Replace("\"", "'");
        return BitConverter.ToString(rom, offset, n).Replace("-", " ");
    }
}
"@

Add-Type -TypeDefinition $csharp
$fullRom = (Resolve-Path $RomPath).Path
$fullOut = Join-Path (Get-Location).Path $OutDir
[NdsUnpacker]::Unpack($fullRom, $fullOut)
