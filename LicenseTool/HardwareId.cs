using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace Astolfo.LicenseTool;

internal static class HardwareId
{
    private const string Fallback = "fallback";

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct HwProfileInfo
    {
        public uint Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 39)] public string Guid;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)] public string Name;
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool GetCurrentHwProfileW(ref HwProfileInfo info);

    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    private static extern bool GetComputerNameA([Out] byte[] buffer, ref uint size);

    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    private static extern bool GetVolumeInformationA(string root, byte[]? volumeName, uint volumeNameSize,
        out uint serial, out uint maxComponent, out uint flags, byte[]? fileSystemName, uint fileSystemNameSize);

    public static string Compute()
    {
        var info = new HwProfileInfo { Size = (uint)Marshal.SizeOf<HwProfileInfo>() };
        var clean = new StringBuilder();
        if (GetCurrentHwProfileW(ref info))
        {
            foreach (char c in info.Guid)
            {
                if (c is not ('{' or '}' or '-'))
                    clean.Append(c);
            }
        }

        if (clean.Length == 0)
            clean.Append(Fallback);

        var name = new byte[256];
        uint nameLength = (uint)name.Length;
        if (!GetComputerNameA(name, ref nameLength))
            nameLength = 0;

        uint serial = 0;
        GetVolumeInformationA("C:\\", null, 0, out serial, out _, out _, null, 0);

        var payload = new byte[clean.Length + nameLength + sizeof(uint)];
        int offset = Encoding.ASCII.GetBytes(clean.ToString(), payload);
        Array.Copy(name, 0, payload, offset, nameLength);
        offset += (int)nameLength;
        BitConverter.TryWriteBytes(payload.AsSpan(offset), serial);

        return Convert.ToHexString(SHA256.HashData(payload)).ToLowerInvariant();
    }
}
