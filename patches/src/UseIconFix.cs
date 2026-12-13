using Mono.Cecil;

namespace OpenKogama.Mods.Patches;

public static class UseIconFix
{
    const string Type = "DesktopPlayModeController";
    const string Method = "HideEUseIcon";
    const int Room = 64;
    const byte Padding = 0xCC;
    const int GuardSize = 18;
    static readonly (string Type, string Method, int Parameters)[] Guarded = [("CrossHair", "UpdateAmmoCount", 1), ("HealthbarLerp", "ExecuteEffect", 0)];
    static readonly string[] Caves = ["OnDrawGizmos", "OnDrawGizmosSelected", "OnValidate"];

    public static bool Apply(ModuleDefinition module) =>
        ColossusLaserFix.Guard(module, Type, Method) | ColossusLaserFix.Guard(module, "HealthbarLerp", "ExecuteEffect");

    public static bool Apply(Il2Cpp il2cpp, Action<string> log)
    {
        if (!il2cpp.Is64Bit) return false;
        bool applied = Hide(il2cpp, log) | Lod(il2cpp, log);
        HashSet<uint> taken = [];
        foreach ((string type, string method, int parameters) in Guarded)
            applied |= Guard(il2cpp, type, method, parameters, taken, log);
        return applied;
    }

    static bool Guard(Il2Cpp il2cpp, string type, string method, int parameters, HashSet<uint> taken, Action<string> log)
    {
        if (il2cpp.Find(type, method, parameters) is not uint rva || il2cpp.Shared(rva)) return false;
        byte[] image = il2cpp.Binary;
        int at = il2cpp.Offset(rva);
        byte[] first = image.AsSpan(at, 5).ToArray();
        if (first[0] != 0x48 || first[1] != 0x89 || first[2] != 0x5C || first[3] != 0x24)
        {
            log($"{Fixes.UseIcon}: {type}.{method} does not start the way this fix knows, left as it is");
            return false;
        }
        HashSet<uint> called = il2cpp.CallTargets();
        uint? found = Caves.SelectMany(name => il2cpp.Named(name, 0))
            .Where(candidate => !taken.Contains(candidate.Rva) && !il2cpp.Shared(candidate.Rva) && !called.Contains(candidate.Rva) && il2cpp.End(candidate.Rva) - candidate.Rva >= GuardSize)
            .OrderByDescending(candidate => candidate.Type, StringComparer.Ordinal)
            .Select(candidate => (uint?)candidate.Rva)
            .FirstOrDefault();
        if (found is not uint cave)
        {
            log($"{Fixes.UseIcon}: no room for the {type}.{method} check");
            return false;
        }

        var code = new List<byte> { 0x48, 0x83, 0x79, 0x10, 0x00, 0x74, 0x0A };
        code.AddRange(first);
        code.Add(0xE9);
        code.AddRange(BitConverter.GetBytes((int)(rva + 5 - (cave + code.Count + 4))));
        code.Add(0xC3);
        code.CopyTo(image, il2cpp.Offset(cave));
        il2cpp.Unrelocate(cave, code.Count);
        image[at] = 0xE9;
        BitConverter.TryWriteBytes(image.AsSpan(at + 1), (int)(cave - (rva + 5)));
        il2cpp.Unrelocate(rva, 5);
        taken.Add(cave);
        return true;
    }

    static bool Hide(Il2Cpp il2cpp, Action<string> log)
    {
        if (il2cpp.Find(Type, Method, 0) is not uint rva) return false;
        byte[] image = il2cpp.Binary;
        int at = il2cpp.Offset(rva);
        if (Original(image, at) is not var (controller, use, gameObject, setActive))
        {
            log($"{Fixes.UseIcon}: {Type}.{Method} does not look like the one this fix knows, left as it is");
            return false;
        }

        var code = new List<byte>();
        var exits = new List<int>();
        void Exit() { code.AddRange([0x74, 0]); exits.Add(code.Count - 1); }
        void Branch(byte opcode, int target)
        {
            code.Add(opcode);
            code.AddRange(BitConverter.GetBytes(target - (at + code.Count + 4)));
        }

        code.AddRange([0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x49, controller, 0x48, 0x85, 0xC9]);
        Exit();
        code.AddRange([0x48, 0x8B, 0x49, use, 0x48, 0x85, 0xC9]);
        Exit();
        code.AddRange([0x48, 0x83, 0x79, 0x10, 0x00]);
        Exit();
        code.AddRange([0x33, 0xD2]);
        Branch(0xE8, gameObject);
        code.AddRange([0x48, 0x85, 0xC0]);
        Exit();
        code.AddRange([0x45, 0x33, 0xC0, 0x33, 0xD2, 0x48, 0x8B, 0xC8, 0x48, 0x83, 0xC4, 0x28]);
        Branch(0xE9, setActive);
        foreach (int exit in exits) code[exit] = (byte)(code.Count - exit - 1);
        code.AddRange([0x48, 0x83, 0xC4, 0x28, 0xC3]);

        il2cpp.Unrelocate(rva, Room);
        code.CopyTo(image, at);
        image.AsSpan(at + code.Count, Room - code.Count).Fill(Padding);
        return true;
    }

    static bool Lod(Il2Cpp il2cpp, Action<string> log)
    {
        if (il2cpp.Find("MVCubeModelInstance", "SetLod", 1) is not uint rva || il2cpp.Shared(rva)) return false;
        byte[] image = il2cpp.Binary;
        int start = il2cpp.Offset(rva);
        int end = start + (int)(il2cpp.End(rva) - rva);
        int? Only(byte[] pattern)
        {
            int? found = null;
            for (int at = start; at + pattern.Length <= end; at++)
            {
                if (!image.AsSpan(at, pattern.Length).SequenceEqual(pattern)) continue;
                if (found is not null) return null;
                found = at;
            }
            return found;
        }
        int? renderer = Only([0x48, 0x8B, 0x78, 0x38, 0x48, 0x85, 0xFF, 0x0F, 0x84]);
        int? native = Only([0x48, 0x8B, 0x5F, 0x10, 0x48, 0x85, 0xDB, 0x0F, 0x84]);
        int? back = Only([0x40, 0x0F, 0xB6, 0xD6, 0x48, 0x8B, 0xCB, 0xFF, 0xD0, 0xE9]);
        if (renderer is not int first || native is not int second || back is not int loop)
        {
            log($"{Fixes.UseIcon}: MVCubeModelInstance.SetLod does not look like the one this fix knows, left as it is");
            return false;
        }
        int head = loop + 14 + BitConverter.ToInt32(image, loop + 10);
        if (head <= start || head >= first)
        {
            log($"{Fixes.UseIcon}: MVCubeModelInstance.SetLod does not loop the way this fix knows, left as it is");
            return false;
        }
        foreach (int at in new[] { first + 9, second + 9 })
        {
            BitConverter.TryWriteBytes(image.AsSpan(at), head - (at + 4));
            il2cpp.Unrelocate(rva + (uint)(at - start), 4);
        }
        return true;
    }

    static (byte Controller, byte Use, int GameObject, int SetActive)? Original(byte[] image, int at)
    {
        if (at < 0 || at + Room > image.Length) return null;
        ReadOnlySpan<byte> s = image.AsSpan(at, Room);
        bool shape = s[..4].SequenceEqual((byte[])[0x48, 0x83, 0xEC, 0x28])
            && s[4..7].SequenceEqual((byte[])[0x48, 0x8B, 0x49]) && s[8..11].SequenceEqual((byte[])[0x48, 0x85, 0xC9]) && s[11] == 0x74
            && s[13..16].SequenceEqual((byte[])[0x48, 0x8B, 0x49]) && s[17..20].SequenceEqual((byte[])[0x48, 0x85, 0xC9]) && s[20] == 0x74
            && s[22..24].SequenceEqual((byte[])[0x33, 0xD2]) && s[24] == 0xE8
            && s[29..32].SequenceEqual((byte[])[0x48, 0x85, 0xC0]) && s[32] == 0x74
            && s[34..46].SequenceEqual((byte[])[0x45, 0x33, 0xC0, 0x33, 0xD2, 0x48, 0x8B, 0xC8, 0x48, 0x83, 0xC4, 0x28]) && s[46] == 0xE9
            && s[51] == 0xE8 && s[56..].ToArray().All(b => b == Padding);
        if (!shape) return null;
        int gameObject = at + 29 + BitConverter.ToInt32(image, at + 25);
        int setActive = at + 51 + BitConverter.ToInt32(image, at + 47);
        return (s[7], s[16], gameObject, setActive);
    }
}
