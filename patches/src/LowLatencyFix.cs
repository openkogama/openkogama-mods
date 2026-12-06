using Mono.Cecil;
using Mono.Cecil.Cil;

namespace OpenKogama.Mods.Patches;

public static class LowLatencyFix
{
    public const int Delay = 150;
    public const int OriginalDelay = 600;
    const int DelaySteps = 3;
    const float OriginalSendInterval = 200f;
    const float OriginalService = 0.07f;
    static readonly float[] SendIntervals = [30f, 32f, 25f, 40f, 50f];
    static readonly float[] Services = [0.01f, 0.015f, 0.016f, 0.02f];
    const string Manager = "TransformNetworkManager";
    const string Listener = "MVNetworkListener";
    const string Reporter = "MVNetworkReporter";
    const string NetworkGame = "MVNetworkGame";
    const byte Lea = 0x8D;
    const byte DoublePrefix = 0x66;
    const byte SinglePrefix = 0xF3;
    const int MaxParameters = 2;
    const uint Writable = 0x80000000;

    public static bool Apply(ModuleDefinition module)
    {
        List<Instruction> steps = Steps(module, Manager) is { Count: DelaySteps } found ? found : Steps(module, Listener);
        List<Instruction> intervals = Floats(module, Reporter, "Update", OriginalSendInterval);
        List<Instruction> services = Floats(module, NetworkGame, "Service", OriginalService);
        if (steps.Count != DelaySteps || intervals is not [Instruction interval] || services.Count > 1) return false;
        foreach (Instruction step in steps) step.Operand = Delay / DelaySteps;
        interval.Operand = SendIntervals[0];
        if (services is [Instruction service]) service.Operand = Services[0];
        return true;
    }

    static List<Instruction> Steps(ModuleDefinition module, string type) =>
        [.. Body(module, type, "Update").Where(i => i.OpCode == OpCodes.Ldc_I4 && i.Operand is OriginalDelay / DelaySteps && i.Next?.OpCode == OpCodes.Sub)];

    static List<Instruction> Floats(ModuleDefinition module, string type, string method, float value) =>
        [.. Body(module, type, method).Where(i => i.OpCode == OpCodes.Ldc_R4 && i.Operand is float constant && constant == value)];

    static IEnumerable<Instruction> Body(ModuleDefinition module, string type, string method) =>
        module.GetType(type)?.Methods.Where(m => m.Name == method && m.HasBody).SelectMany(m => m.Body.Instructions) ?? [];


    public static bool Apply(Il2Cpp il2cpp, Action<string> log)
    {
        byte[] image = il2cpp.Binary;
        List<int> delays = [.. Sites(il2cpp, Manager, "Update").Where(at => DelayAt(image, at))];
        List<(int At, uint Rva)> intervals = [.. Operands(il2cpp, Reporter, "Update", OriginalSendInterval)];
        List<(int At, uint Rva)> services = [.. Operands(il2cpp, NetworkGame, "Service", OriginalService)];
        if (delays is not [int delay] || intervals is not [var interval] || services is not [var service])
        {
            log($"{Fixes.LowLatency}: found the delay {delays.Count}, the send interval {intervals.Count} and the service limit {services.Count} times, left as it is");
            return false;
        }
        var pe = new Pe(image);
        if (Constant(image, pe, interval.Rva, SendIntervals) is not uint send || Constant(image, pe, service.Rva, Services) is not uint serve)
        {
            log($"{Fixes.LowLatency}: found no read-only constant to point the game at, left as it is");
            return false;
        }
        BitConverter.TryWriteBytes(image.AsSpan(delay + 2), -Delay);
        Point(il2cpp, interval.At, send);
        Point(il2cpp, service.At, serve);
        return true;
    }

    static IEnumerable<int> Sites(Il2Cpp il2cpp, string type, string method)
    {
        for (int parameters = 0; parameters <= MaxParameters; parameters++)
        {
            if (il2cpp.Find(type, method, parameters) is not uint rva) continue;
            int start = il2cpp.Offset(rva), end = start + (int)(il2cpp.End(rva) - rva);
            for (int at = start; at < end; at++) yield return at;
        }
    }

    static bool DelayAt(byte[] image, int at) =>
        at + 6 <= image.Length && image[at] == Lea && (image[at + 1] & 0xC0) == 0x80 && (image[at + 1] & 7) != 4
        && BitConverter.ToInt32(image, at + 2) == -OriginalDelay;

    static IEnumerable<(int At, uint Rva)> Operands(Il2Cpp il2cpp, string type, string method, float value)
    {
        byte[] image = il2cpp.Binary;
        foreach (int at in Sites(il2cpp, type, method))
            if (OperandAt(image, at) is int operand && Target(il2cpp, operand) is uint rva && Float(image, rva) == value)
                yield return (operand, rva);
    }

    static int? OperandAt(byte[] image, int at)
    {
        bool load = image[at] == SinglePrefix;
        int opcode = load ? at + 1 : at;
        if (opcode + 7 > image.Length || image[opcode] != 0x0F || (image[opcode + 2] & 0xC7) != 0x05) return null;
        if (!load && at > 0 && image[at - 1] is DoublePrefix or SinglePrefix) return null;
        bool known = load ? image[opcode + 1] == 0x10 : image[opcode + 1] is 0x2E or 0x2F;
        return known ? opcode + 3 : null;
    }

    static uint? Target(Il2Cpp il2cpp, int operand)
    {
        byte[] image = il2cpp.Binary;
        if (il2cpp.Is64Bit) return Rva(image, operand + 4) is uint next ? (uint)(next + BitConverter.ToInt32(image, operand)) : null;
        ulong address = BitConverter.ToUInt32(image, operand);
        return address > il2cpp.ImageBase ? (uint)(address - il2cpp.ImageBase) : null;
    }

    static float? Float(byte[] image, uint rva) =>
        Sections(image).FirstOrDefault(s => rva >= s.Va && rva + 4 <= s.Va + s.Size) is { Size: > 0 } section && section.Raw + (rva - section.Va) + 4 <= image.Length
            ? BitConverter.ToSingle(image, (int)(section.Raw + rva - section.Va))
            : null;

    static uint? Constant(byte[] image, Pe pe, uint near, float[] values)
    {
        if (Sections(image).FirstOrDefault(s => near >= s.Va && near < s.Va + s.Size) is not { Size: > 0 } section || (section.Flags & Writable) != 0) return null;
        foreach (float value in values)
        {
            int bits = BitConverter.SingleToInt32Bits(value);
            List<uint> found = [];
            for (uint offset = 0; offset + 4 <= section.Size && section.Raw + offset + 4 <= image.Length; offset += 4)
                if (BitConverter.ToInt32(image, (int)(section.Raw + offset)) == bits) found.Add(section.Va + offset);
            foreach (uint rva in found.OrderBy(rva => Math.Abs((long)rva - near)))
                if (!pe.Relocations(rva, 4, false)) return rva;
        }
        return null;
    }

    static uint? Rva(byte[] image, int offset) =>
        Sections(image).FirstOrDefault(s => offset >= s.Raw && offset < s.Raw + s.Size) is { Size: > 0 } section ? (uint)(offset - section.Raw + section.Va) : null;

    static IEnumerable<(uint Va, uint Size, uint Raw, uint Flags)> Sections(byte[] image)
    {
        int header = BitConverter.ToInt32(image, 0x3C);
        int table = header + 24 + BitConverter.ToUInt16(image, header + 20);
        for (int i = 0; i < BitConverter.ToUInt16(image, header + 6); i++)
        {
            int at = table + i * 40;
            yield return (BitConverter.ToUInt32(image, at + 12), Math.Min(BitConverter.ToUInt32(image, at + 8), BitConverter.ToUInt32(image, at + 16)),
                BitConverter.ToUInt32(image, at + 20), BitConverter.ToUInt32(image, at + 36));
        }
    }

    static void Point(Il2Cpp il2cpp, int operand, uint rva)
    {
        if (il2cpp.Is64Bit) BitConverter.TryWriteBytes(il2cpp.Binary.AsSpan(operand), (int)(rva - Rva(il2cpp.Binary, operand + 4)!.Value));
        else BitConverter.TryWriteBytes(il2cpp.Binary.AsSpan(operand), (uint)(il2cpp.ImageBase + rva));
    }
}
