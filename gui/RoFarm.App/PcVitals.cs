using System.Runtime.InteropServices;

namespace RoFarm.App;

public sealed class PcVitals
{
    ulong _prevIdle;
    ulong _prevKernel;
    ulong _prevUser;
    bool _hasCpuSample;

    public PcVitalsSnapshot Sample(int runningAlts, double altsRamMb)
    {
        double cpu = SampleCpu();
        var (usedGb, totalGb, availMb) = SampleMemory();

        // Each headless RoHeadless instance typically uses ~35-55 MB RAM depending on place size.
        double estPerAltMb = runningAlts > 0 && altsRamMb > 10
            ? Math.Clamp(altsRamMb / runningAlts, 25.0, 200.0)
            : 45.0;
        // Leave 1.5 GB headroom for Windows & GUI.
        double usableMb = Math.Max(0, availMb - 1536.0);
        int estMore = (int)Math.Floor(usableMb / estPerAltMb);

        return new PcVitalsSnapshot
        {
            CpuPercent = Math.Round(cpu, 1),
            RamUsedGb = Math.Round(usedGb, 2),
            RamTotalGb = Math.Round(totalGb, 1),
            AltsRamMb = Math.Round(altsRamMb, 1),
            RunningAlts = runningAlts,
            EstimatedMoreAlts = Math.Clamp(estMore, 0, 500),
        };
    }

    double SampleCpu()
    {
        if (!GetSystemTimes(out var idle, out var kernel, out var user))
            return 0;

        ulong i = ToUInt64(idle);
        ulong k = ToUInt64(kernel);
        ulong u = ToUInt64(user);

        if (!_hasCpuSample)
        {
            _prevIdle = i;
            _prevKernel = k;
            _prevUser = u;
            _hasCpuSample = true;
            return 0;
        }

        ulong di = i - _prevIdle;
        ulong dk = k - _prevKernel;
        ulong du = u - _prevUser;
        _prevIdle = i;
        _prevKernel = k;
        _prevUser = u;

        ulong total = dk + du;
        if (total == 0) return 0;
        double busy = (double)(total - di) / total * 100.0;
        return Math.Clamp(busy, 0, 100);
    }

    static (double UsedGb, double TotalGb, double AvailMb) SampleMemory()
    {
        var mem = new MEMORYSTATUSEX { dwLength = (uint)Marshal.SizeOf<MEMORYSTATUSEX>() };
        if (!GlobalMemoryStatusEx(ref mem))
            return (0, 0, 0);

        const double gb = 1024.0 * 1024.0 * 1024.0;
        const double mb = 1024.0 * 1024.0;
        double totalGb = mem.ullTotalPhys / gb;
        double usedGb = (mem.ullTotalPhys - mem.ullAvailPhys) / gb;
        double availMb = mem.ullAvailPhys / mb;
        return (usedGb, totalGb, availMb);
    }

    static ulong ToUInt64(FILETIME ft) => ((ulong)ft.dwHighDateTime << 32) | ft.dwLowDateTime;

    [StructLayout(LayoutKind.Sequential)]
    struct FILETIME
    {
        public uint dwLowDateTime;
        public uint dwHighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct MEMORYSTATUSEX
    {
        public uint dwLength;
        public uint dwMemoryLoad;
        public ulong ullTotalPhys;
        public ulong ullAvailPhys;
        public ulong ullTotalPageFile;
        public ulong ullAvailPageFile;
        public ulong ullTotalVirtual;
        public ulong ullAvailVirtual;
        public ulong ullAvailExtendedVirtual;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetSystemTimes(out FILETIME lpIdleTime, out FILETIME lpKernelTime, out FILETIME lpUserTime);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX lpBuffer);
}
