using System;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace CameraTunnel.Panel;

/// <summary>
/// The host program this panel belongs to, and the check that a pipe is
/// really served by it.
/// </summary>
internal static class HostProgram
{
    /// <summary>
    /// Its file: one folder up from the panel, in the build folder and when
    /// installed alike.
    /// </summary>
    public static string FilePath { get; } =
        Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "cameratunnel-host.exe"));

    /// <summary>
    /// True if the program at the other end of the pipe is the host program
    /// beside this panel. The pipe's name can be taken by any program of the
    /// signed-in user that starts first, a sandboxed one included; such a
    /// program could show a false status and swallow a Pause. So the panel
    /// asks Windows which process serves the pipe and compares that process's
    /// program file with the host program's, as files, not as spellings of a
    /// path. The process must also run at this panel's integrity level or
    /// above: a sandboxed program can start the real host program as a
    /// sandboxed process and work it from outside, and that copy's file is
    /// the right one.
    /// </summary>
    public static bool Serves(NamedPipeClientStream pipe)
    {
        try
        {
            if (!GetNamedPipeServerProcessId(pipe.SafePipeHandle, out uint processId)) return false;
            using SafeProcessHandle process = OpenProcess(QueryLimitedInformation, false, processId);
            if (process.IsInvalid) return false;
            char[] name = new char[32768];
            uint length = (uint)name.Length;
            if (!QueryFullProcessImageNameW(process, 0, name, ref length)) return false;
            if (!SameFile(new string(name, 0, (int)length), FilePath)) return false;
            using Process self = Process.GetCurrentProcess();
            long theirs = IntegrityLevel(process);
            long mine = IntegrityLevel(self.SafeHandle);
            return theirs >= 0 && mine >= 0 && theirs >= mine;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException
                                      or NotSupportedException or ObjectDisposedException
                                      or InvalidOperationException)
        {
            return false;
        }
    }

    private static bool SameFile(string first, string second)
    {
        const FileShare anything = FileShare.ReadWrite | FileShare.Delete;
        using SafeFileHandle a = File.OpenHandle(first, FileMode.Open, FileAccess.Read, anything);
        using SafeFileHandle b = File.OpenHandle(second, FileMode.Open, FileAccess.Read, anything);
        return GetFileInformationByHandle(a, out FileInformation one) &&
               GetFileInformationByHandle(b, out FileInformation two) &&
               one.VolumeSerialNumber == two.VolumeSerialNumber &&
               one.FileIndexHigh == two.FileIndexHigh && one.FileIndexLow == two.FileIndexLow;
    }

    /// <summary>
    /// The process's integrity level (0x1000 low, 0x2000 medium, 0x3000 high),
    /// or -1 if it cannot be read.
    /// </summary>
    private static long IntegrityLevel(SafeProcessHandle process)
    {
        if (!OpenProcessToken(process, TokenQuery, out IntPtr token)) return -1;
        IntPtr buffer = IntPtr.Zero;
        try
        {
            GetTokenInformation(token, TokenIntegrityLevel, IntPtr.Zero, 0, out uint size);
            if (size < (uint)IntPtr.Size || size > 1024) return -1;
            buffer = Marshal.AllocHGlobal((int)size);
            if (!GetTokenInformation(token, TokenIntegrityLevel, buffer, size, out _)) return -1;
            IntPtr sid = Marshal.ReadIntPtr(buffer);   // TOKEN_MANDATORY_LABEL.Label.Sid
            if (sid == IntPtr.Zero || !IsValidSid(sid)) return -1;
            byte parts = Marshal.ReadByte(GetSidSubAuthorityCount(sid));
            if (parts == 0) return -1;
            return (uint)Marshal.ReadInt32(GetSidSubAuthority(sid, (uint)(parts - 1)));
        }
        finally
        {
            if (buffer != IntPtr.Zero) Marshal.FreeHGlobal(buffer);
            CloseHandle(token);
        }
    }

    // ---- Windows calls --------------------------------------------------------

    private const uint QueryLimitedInformation = 0x1000;   // PROCESS_QUERY_LIMITED_INFORMATION
    private const uint TokenQuery = 0x0008;                // TOKEN_QUERY
    private const int TokenIntegrityLevel = 25;            // TOKEN_INFORMATION_CLASS

    // 52 bytes. The three times are FILETIMEs, two 32-bit halves each: declared
    // as 64-bit numbers they would be moved to 8-byte boundaries and every
    // field after them would be read from the wrong place.
    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    private struct FileInformation   // BY_HANDLE_FILE_INFORMATION
    {
        public uint FileAttributes;
        public uint CreationTimeLow;
        public uint CreationTimeHigh;
        public uint LastAccessTimeLow;
        public uint LastAccessTimeHigh;
        public uint LastWriteTimeLow;
        public uint LastWriteTimeHigh;
        public uint VolumeSerialNumber;
        public uint FileSizeHigh;
        public uint FileSizeLow;
        public uint NumberOfLinks;
        public uint FileIndexHigh;
        public uint FileIndexLow;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetNamedPipeServerProcessId(SafePipeHandle pipe, out uint processId);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern SafeProcessHandle OpenProcess(
        uint access, [MarshalAs(UnmanagedType.Bool)] bool inherit, uint processId);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool QueryFullProcessImageNameW(
        SafeProcessHandle process, uint flags, [Out] char[] name, ref uint size);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetFileInformationByHandle(SafeFileHandle file, out FileInformation info);

    [DllImport("advapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool OpenProcessToken(SafeProcessHandle process, uint access, out IntPtr token);

    [DllImport("advapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetTokenInformation(
        IntPtr token, int informationClass, IntPtr information, uint length, out uint needed);

    [DllImport("advapi32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool IsValidSid(IntPtr sid);

    [DllImport("advapi32.dll")]
    private static extern IntPtr GetSidSubAuthorityCount(IntPtr sid);

    [DllImport("advapi32.dll")]
    private static extern IntPtr GetSidSubAuthority(IntPtr sid, uint index);

    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseHandle(IntPtr handle);
}
