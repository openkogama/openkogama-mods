namespace OpenKogama.Mods.Patches;

public static class VehicleSeatFix
{
    const string Type = "AvatarModifierPackages";
    const string Method = "RemoveModifierPackage";
    const int Parameters = 2;
    const int CompareSize = 4;
    const int JumpSize = 6;
    const int Reach = 16;
    const byte Compare = 0x83;
    const byte Count = 0x18;
    const byte LongJump = 0x0F;
    const byte Greater = 0x8F;
    const byte NotEqual = 0x85;
    const byte BelowOrEqual = 0x86;

    public static bool Apply(Il2Cpp il2cpp, Action<string> log)
    {
        if (!il2cpp.Is64Bit || il2cpp.Find(Type, Method, Parameters) is not uint rva || il2cpp.Shared(rva)) return false;
        byte[] image = il2cpp.Binary;
        int start = il2cpp.Offset(rva);
        int end = start + (int)(il2cpp.End(rva) - rva);
        List<int> found = [.. Enumerable.Range(start, Math.Max(0, end - start - CompareSize - JumpSize)).Where(at => Unguarded(image, at, end))];
        if (found is not [int only])
        {
            log($"{Fixes.VehicleSeat}: {Type}.{Method} has the check for one modifier {found.Count} times, left as it is");
            return false;
        }
        image[only + CompareSize + 1] = NotEqual;
        return true;
    }

    static bool Unguarded(byte[] image, int at, int end)
    {
        if (!Check(image, at, 1, Greater)) return false;
        for (int next = at + CompareSize + JumpSize; next <= at + CompareSize + JumpSize + Reach && next + CompareSize + JumpSize <= end; next++)
            if (image[next + 1] == image[at + 1] && Check(image, next, 0, BelowOrEqual)) return true;
        return false;
    }

    static bool Check(byte[] image, int at, byte value, byte jump) =>
        image[at] == Compare && (image[at + 1] & 0xF8) == 0x78 && image[at + 1] != 0x7C && image[at + 2] == Count && image[at + 3] == value
        && image[at + CompareSize] == LongJump && image[at + CompareSize + 1] == jump;
}
