using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

/// <summary>
/// Keeps the host-image mapping of the Astolfo module invisible during the
/// client's periodic image-integrity ticks (observed at launch+~48.9s and every
/// ~48s afterwards, 0.751.0.7511605). The module lives in a signed system DLL
/// view (host image), so every tick the client's threads are suspended, the
/// executable pages of the overwritten region are swapped back to the original
/// host bytes, and afterwards the module bytes are restored.
///
/// Hyperion's integrity check is deferred until a thread returns from a syscall
/// (process instrumentation callback). While the image is hidden a small set of
/// idle engine threads blocked in finite waits is resumed at staggered times
/// across the gap and kept running until the gap ends: every wakeup is a
/// kernel->user return, so the first one after the tick is due runs the deferred
/// check against the pristine image, and keeping the thread running lets that
/// check finish before the module image is shown again. Resuming every engine
/// thread is NOT safe: busy engine threads call into module code (hooks) and the
/// module's own code/VEH is swapped out during the hidden phase.
///
/// The integrity check covers the whole mapped image (both RX and RO pages; a
/// single zeroed RO page triggers the tick), so every page of the module image
/// is swapped back to the host snapshot, not just the executable sections.
///
/// The tick schedule is completion-anchored: next_due ~= completion + 48.0s,
/// so the hidden-resume span advances by Period + Step each cycle; due times
/// that fall before the span are clamped to its start, which keeps the span
/// aligned instead of drifting out of a fixed window.
/// </summary>
internal static class ImageMaintenance
{
    public const double FirstGapStart = 48.2;
    // Short hidden window: suspend+capture+write takes ~0.3 s, so with a 0.25 s
    // lead the image is hidden right at the gap start. Keeping the image hidden
    // only for the gap itself (1.2 s) is what survives repeated ticks (6/6
    // windows, live31); long hidden spans (2.5 s+ before the gap) died while the
    // image was hidden.
    public const double HideLead = 0.25;
    public const double GapDuration = 1.2;
    public const double Period = 48.0;
    public const double Step = 0.4;
    // Worker-factory waiters only (same as ASTOLFO_MAINT_ALL=5): they are the
    // idle engine workers that actually return from their syscall on resume, which
    // runs Hyperion's instrumentation callback and the deferred tick check while
    // the image is hidden.
    public const int DefaultAllMode = 5;

    private static readonly bool DryRun = Environment.GetEnvironmentVariable("ASTOLFO_MAINT_DRY") == "1";
    private static readonly bool DumpThreads = Environment.GetEnvironmentVariable("ASTOLFO_MAINT_DUMP") == "1";
    private static readonly double LeadSeconds =
        double.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_LEAD"), System.Globalization.NumberStyles.Float,
                        System.Globalization.CultureInfo.InvariantCulture, out double lead) && lead >= 0 ? lead : HideLead;
    private static readonly double GapSeconds =
        double.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_GAP"), System.Globalization.NumberStyles.Float,
                        System.Globalization.CultureInfo.InvariantCulture, out double gap) && gap > 0 ? gap : GapDuration;

    private const uint ProcessAllAccess = 0x1F0FFF;
    private const uint ThreadAllAccess = 0x1FFF;
    private const uint ThreadQueryInformation = 0x0040;
    private const uint PageReadWrite = 0x04;
    private const uint MemCommit = 0x1000;
    private const uint PageExecuteMask = 0x10 | 0x20 | 0x40 | 0x80;
    private const int ContextSize = 0x4D0;
    private const uint ContextFull = 0x0010000B;

    private sealed class HideRange
    {
        public uint Rva;
        public byte[] Pristine = Array.Empty<byte>();
        public byte[] Module = Array.Empty<byte>();
    }

    private sealed class ThreadEntry
    {
        public int Tid;
        public IntPtr Handle;
        public int Count;
        public bool Resumed;
        public ulong ResumeRip;
        public double CpuAtResume;
        public bool Returned;
        public double ResumeAt;
        public bool StageSlotFired;
        public bool StageFinished;
        public bool IsWorker;
    }

    private sealed class StageCand
    {
        public ThreadEntry Entry = null!;
        public double Cpu;
        public ulong Rip;
        public string Wait = "";
        public double RemainingMs;
        public bool Worker;
        public bool Proven;
        public ulong Ctx;
        public ulong Wf;
    }

    private static readonly object Gate = new();
    private static readonly Dictionary<int, CancellationTokenSource> Running = new();

    public static bool Start(int pid, ulong imageBase, string snapshotDir, string moduleDllPath, Action<string> log)
    {
        if (pid <= 0 || imageBase == 0 || !Directory.Exists(snapshotDir))
        {
            log($"maint: invalid start args pid={pid} base=0x{imageBase:x} snap={snapshotDir}");
            return false;
        }
        lock (Gate)
        {
            if (Running.ContainsKey(pid))
                return true;
            try
            {
                string pristinePath = Path.Combine(snapshotDir, "host_pristine.bin");
                if (!File.Exists(pristinePath))
                {
                    log($"maint: snapshot files missing in {snapshotDir}");
                    return false;
                }
                byte[] pristine = File.ReadAllBytes(pristinePath);
                (uint Rva, uint Len)[] ranges = BuildHideRanges(moduleDllPath, pristine);
                if (ranges.Length == 0)
                {
                    log("maint: module has no executable ranges");
                    return false;
                }
                uint imageSize = 0;
                foreach ((uint rva, uint len) in ranges)
                    imageSize = Math.Max(imageSize, rva + len);
                var hide = new List<HideRange>();
                foreach ((uint rva, uint len) in ranges)
                {
                    if ((ulong)rva + len > (ulong)pristine.Length)
                        continue;
                    var item = new HideRange { Rva = rva };
                    item.Pristine = new byte[len];
                    Buffer.BlockCopy(pristine, (int)rva, item.Pristine, 0, (int)len);
                    hide.Add(item);
                }
                if (hide.Count == 0)
                {
                    log("maint: no hide ranges inside snapshot");
                    return false;
                }
                var cts = new CancellationTokenSource();
                Running[pid] = cts;
                (uint Rva, uint Len)[] moduleExec = ParseExecRanges(File.ReadAllBytes(moduleDllPath))
                    .Where(r => r.Rva != 0).ToArray();
                var thread = new Thread(() => Run(pid, imageBase, imageSize, hide.ToArray(), moduleExec, cts, log))
                {
                    IsBackground = true,
                    Name = "AstolfoImageMaint"
                };
                thread.Start();
                log($"maint: started pid={pid} base=0x{imageBase:x} size=0x{imageSize:x} ranges=" +
                    string.Join(",", hide.Select(r => $"0x{r.Rva:x}+0x{r.Pristine.Length:x}")));
                return true;
            }
            catch (Exception ex)
            {
                log("maint: start failed: " + ex.Message);
                return false;
            }
        }
    }

    public static void Stop(int pid)
    {
        lock (Gate)
        {
            if (Running.TryGetValue(pid, out CancellationTokenSource? cts))
            {
                Running.Remove(pid);
                try { cts.Cancel(); } catch { }
                try { cts.Dispose(); } catch { }
            }
        }
    }

    private static List<(uint Rva, uint Len)> ParseExecRanges(byte[] data)
    {
        var list = new List<(uint Rva, uint Len)>();
        if (data.Length < 0x40 || data[0] != (byte)'M' || data[1] != (byte)'Z')
            return list;
        int pe = BitConverter.ToInt32(data, 0x3C);
        if (pe <= 0 || pe + 24 > data.Length || BitConverter.ToUInt32(data, pe) != 0x00004550)
            return list;
        ushort sections = BitConverter.ToUInt16(data, pe + 6);
        ushort optSize = BitConverter.ToUInt16(data, pe + 20);
        uint sizeOfImage = BitConverter.ToUInt32(data, pe + 24 + 56);
        int sectionStart = pe + 24 + optSize;
        // PE headers are swapped back as well; nothing executes from there
        // while the client threads are suspended.
        list.Add((0, Math.Min(0x1000u, sizeOfImage)));
        for (int i = 0; i < sections; i++)
        {
            int o = sectionStart + i * 40;
            if (o + 40 > data.Length)
                break;
            uint virtualSize = BitConverter.ToUInt32(data, o + 8);
            uint virtualAddress = BitConverter.ToUInt32(data, o + 12);
            uint rawSize = BitConverter.ToUInt32(data, o + 16);
            uint characteristics = BitConverter.ToUInt32(data, o + 36);
            if ((characteristics & 0x20000000u) == 0)
                continue;
            uint len = Math.Max(virtualSize, rawSize);
            len = (len + 0xFFFu) & ~0xFFFu;
            if (len == 0 || virtualAddress >= sizeOfImage)
                continue;
            if (virtualAddress + len > sizeOfImage)
                len = sizeOfImage - virtualAddress;
            list.Add((virtualAddress, len));
        }
        return list;
    }

    private static (uint Rva, uint Len)[] BuildHideRanges(string dllPath, byte[] hostPristine)
    {
        byte[] module = File.ReadAllBytes(dllPath);
        uint moduleSize = 0;
        if (module.Length >= 0x40 && module[0] == (byte)'M' && module[1] == (byte)'Z')
        {
            int pe = BitConverter.ToInt32(module, 0x3C);
            if (pe > 0 && pe + 24 + 60 <= module.Length && BitConverter.ToUInt32(module, pe) == 0x00004550)
                moduleSize = BitConverter.ToUInt32(module, pe + 24 + 56);
        }
        if (moduleSize == 0)
        {
            foreach ((uint rva, uint len) in ParseExecRanges(module))
                moduleSize = Math.Max(moduleSize, rva + len);
        }
        if (moduleSize == 0)
            return Array.Empty<(uint, uint)>();
        moduleSize = Math.Min(moduleSize, (uint)hostPristine.Length);
        // The injector copies the whole module image (sizeOfImage) over the host
        // view, so every page of that span differs from the host bytes. The
        // integrity check verifies RX and RO pages alike (zeroing a single RO
        // page triggers the tick), hence the entire copied span is hidden.
        return new[] { (0u, moduleSize) };
    }

    private static void Run(int pid, ulong baseAddr, uint imageSize, HideRange[] ranges,
                            (uint Rva, uint Len)[] moduleExec, CancellationTokenSource cts, Action<string> log)
    {
        CancellationToken ct = cts.Token;
        try
        {
            IntPtr h = OpenProcess(ProcessAllAccess, false, pid);
            if (h == IntPtr.Zero)
            {
                log($"maint: OpenProcess failed pid={pid} err={Marshal.GetLastWin32Error()}");
                return;
            }
            try
            {
                if (!GetProcessTimes(h, out FILETIME creation, out _, out _, out _))
                {
                    log($"maint: GetProcessTimes failed err={Marshal.GetLastWin32Error()}");
                    return;
                }
                long ft = ((long)creation.dwHighDateTime << 32) | creation.dwLowDateTime;
                DateTime creationUtc = DateTime.FromFileTimeUtc(ft);
                double startEl = (DateTime.UtcNow - creationUtc).TotalSeconds;
                log($"maint: pid={pid} creation={creationUtc:HH:mm:ss.fff}Z nowEl=+{startEl:F2} base=0x{baseAddr:x}");

                var suspended = new Dictionary<int, ThreadEntry>();
                var blacklist = new HashSet<int>();
                var proven = new HashSet<int>();
                bool stubMode = Environment.GetEnvironmentVariable("ASTOLFO_MAINT_STUB") == "1";
                IntPtr stubThread = IntPtr.Zero;
                ulong stubCode = 0;
                int stubTid = 0;
                double nextGapStart = FirstGapStart;
                bool hidden = false;
                bool gapActive = false;
                double gapEnd = 0;
                int windows = 0;
                double lastSweep = 0;
                double lastProgress = 0;
                var stageList = new List<StageCand>();
                while (!ct.IsCancellationRequested)
                {
                    if (WaitForSingleObject(h, 0) == 0)
                    {
                        log("maint: client exited");
                        break;
                    }
                    double el = (DateTime.UtcNow - creationUtc).TotalSeconds;
                    // Injecting after a tick window has passed used to leave
                    // nextGapStart at 48.2 forever: the hide condition never
                    // matched again and Hyperion's next tick killed the client.
                    while (!hidden && el >= nextGapStart + GapSeconds)
                        nextGapStart += Period + Step;

                    if (!hidden && el >= nextGapStart - LeadSeconds && el < nextGapStart + GapSeconds)
                    {
                        double el0 = el;
                        var sw = Stopwatch.StartNew();
                        SuspendAll(h, pid, suspended, log);
                        long tSusp = sw.ElapsedMilliseconds;
                        bool ok = CaptureLiveRanges(h, baseAddr, ranges, log);
                        long tCap = sw.ElapsedMilliseconds - tSusp;
                        if (ok)
                        {
                            // Threads created during capture must not run against the
                            // half-hidden image.
                            int late = SweepNewThreads(h, pid, suspended, stubTid);
                            if (late > 0)
                                log($"maint: late threads suspended={late} total={suspended.Count}");
                        }
                        if (ok && !DryRun)
                            ok = WriteRanges(h, baseAddr, ranges, show: false, log);
                        long tWrite = sw.ElapsedMilliseconds - tSusp - tCap;
                        hidden = ok;
                        lastSweep = el;
                        log($"maint: hide ok={ok} dry={DryRun} lead={LeadSeconds:F2} launch+{el0:F2} threads={suspended.Count} gapStart={nextGapStart:F2} " +
                            $"suspend={tSusp}ms capture={tCap}ms write={tWrite}ms");
                        if (!ok)
                            break;
                    }
                    if (hidden)
                    {
                        // Keep sweeping new threads both before and during the gap:
                        // a fresh thread entering hidden/restored pages would fault.
                        if (el - lastSweep >= 0.01)
                        {
                            lastSweep = el;
                            int added = SweepNewThreads(h, pid, suspended, stubTid);
                            if (added > 0)
                                log($"maint: sweep added={added} total={suspended.Count}");
                        }
                        if (!gapActive && el >= nextGapStart)
                        {
                            gapEnd = nextGapStart + GapSeconds;
                            if (stubMode)
                            {
                                if (stubThread == IntPtr.Zero)
                                    stubThread = CreateSyscallStubThread(h, log, out stubCode, out stubTid);
                                if (stubThread != IntPtr.Zero)
                                {
                                    uint prevStub = ResumeThread(stubThread);
                                    log($"maint: stub thread resumed prev={prevStub} at launch+{el:F2}");
                                }
                                stageList = new List<StageCand>();
                            }
                            else
                            {
                                stageList = SelectStagedWaiters(h, baseAddr, moduleExec, suspended, blacklist, proven, log);
                            }
                            int n = stageList.Count;
                            double first = nextGapStart + 0.03;
                            double last = Math.Min(gapEnd - 0.6, first + 0.25);
                            for (int i = 0; i < n; i++)
                            {
                                ThreadEntry entry = stageList[i].Entry;
                                entry.ResumeAt = n == 1 ? first : first + (last - first) * i / (n - 1);
                                entry.StageSlotFired = false;
                                entry.StageFinished = false;
                            }
                            gapActive = true;
                            lastProgress = el;
                            log($"maint: gap begin launch+{el:F2} until+{gapEnd:F2} staged={n}");
                            if (n == 0)
                                log("maint: WARNING no staged safe waiters");
                        }
                        if (gapActive)
                        {
                            foreach (StageCand cand in stageList)
                            {
                                ThreadEntry entry = cand.Entry;
                                if (entry.StageSlotFired || el < entry.ResumeAt)
                                    continue;
                                int done = ResumeThreads(entry);
                                entry.StageSlotFired = true;
                                if (done == 0)
                                {
                                    entry.StageFinished = true;
                                    log($"maint: stage resume FAILED tid={entry.Tid} launch+{el:F2}");
                                    continue;
                                }
                                entry.Resumed = true;
                                entry.ResumeAt = el;
                                entry.ResumeRip = cand.Rip;
                                entry.CpuAtResume = cand.Cpu;
                                entry.Returned = false;
                                entry.IsWorker = cand.Worker;
                                log($"maint: stage resume tid={entry.Tid} launch+{el:F2} cpu={cand.Cpu:F2}s " +
                                    $"rip=0x{cand.Rip:x} ctx=0x{cand.Ctx:x} wf=0x{cand.Wf:x} proven={cand.Proven} wait={cand.Wait}");
                            }
                            if (el - lastProgress >= 0.002)
                            {
                                lastProgress = el;
                                CheckResumedProgress(h, baseAddr, moduleExec, suspended, proven, el, log);
                            }
                        }
                    }
                    if (gapActive)
                    {
                        if (el >= gapEnd)
                        {
                            if (stubThread != IntPtr.Zero)
                            {
                                SuspendThread(stubThread);
                                ulong counter = 0;
                                IntPtr cbuf = Marshal.AllocHGlobal(8);
                                try
                                {
                                    if (ReadProcessMemory(h, (IntPtr)(long)(stubCode + 0x200), cbuf, (IntPtr)8, out IntPtr cgot) && cgot.ToInt64() == 8)
                                        counter = (ulong)Marshal.ReadInt64(cbuf);
                                }
                                finally { Marshal.FreeHGlobal(cbuf); }
                                double stubCpu = 0;
                                if (GetThreadTimes(stubThread, out FILETIME _, out FILETIME _, out FILETIME sk, out FILETIME su))
                                    stubCpu = (((long)sk.dwHighDateTime << 32) | sk.dwLowDateTime) / 1e7 +
                                              (((long)su.dwHighDateTime << 32) | su.dwLowDateTime) / 1e7;
                                log($"maint: stub suspended at launch+{el:F2} counter={counter} cpu={stubCpu:F3}s");
                            }
                            int resusp = 0, returned = 0, waiting = 0;
                            foreach (ThreadEntry entry in suspended.Values)
                            {
                                if (!entry.Resumed)
                                    continue;
                                if (entry.Returned)
                                    returned++;
                                else
                                    waiting++;
                                int restored = 0;
                                for (int i = 0; i < entry.Count; i++)
                                {
                                    if (SuspendThread(entry.Handle) != 0xFFFFFFFF)
                                        restored++;
                                }
                                entry.Resumed = false;
                                if (restored > 0)
                                    resusp++;
                            }
                            bool ok = DryRun || WriteRanges(h, baseAddr, ranges, show: true, log);
                            log($"maint: show ok={ok} dry={DryRun} launch+{el:F2} resuspended={resusp} returned={returned} waiting={waiting}");
                            ResumeAll(suspended);
                            hidden = false;
                            gapActive = false;
                            windows++;
                            nextGapStart += Period + Step;
                            if (!ok)
                                break;
                        }
                    }
                    Thread.Sleep(gapActive ? 2 : (hidden ? 6 : 8));
                }
                if (hidden)
                {
                    WriteRanges(h, baseAddr, ranges, show: true, null);
                    ResumeAll(suspended);
                    log("maint: cleanup restore+resume");
                }
                if (stubThread != IntPtr.Zero)
                {
                    TerminateThread(stubThread, 0);
                    CloseHandle(stubThread);
                    stubThread = IntPtr.Zero;
                }
                if (stubCode != 0)
                {
                    VirtualFreeEx(h, (IntPtr)(long)stubCode, IntPtr.Zero, 0x8000);
                    stubCode = 0;
                }
            }
            finally
            {
                CloseHandle(h);
            }
        }
        catch (Exception ex)
        {
            log("maint: loop failed: " + ex.Message);
        }
        finally
        {
            lock (Gate)
            {
                if (Running.TryGetValue(pid, out CancellationTokenSource? cur) && ReferenceEquals(cur, cts))
                    Running.Remove(pid);
            }
        }
    }

    private static int ResumeThreads(ThreadEntry entry)
    {
        int done = 0;
        for (int i = 0; i < entry.Count; i++)
        {
            if (ResumeThread(entry.Handle) == 0xFFFFFFFF)
                break;
            done++;
        }
        return done;
    }

    // Picks idle engine threads that are safe to wake inside the hidden gap:
    // not module-owned (no module return address on the stack), not the busy
    // engine threads (they run Lua and call module hooks), and blocked in an
    // ntdll wait with a finite timeout. HideLead (2.5 s) is longer than MaxWait
    // (2.2 s), so their kernel wait has already expired by the gap start and the
    // first resume returns from the syscall immediately, which runs Hyperion's
    // process instrumentation callback (and the deferred tick check once due).
    private static List<StageCand> SelectStagedWaiters(IntPtr h, ulong baseAddr, (uint Rva, uint Len)[] moduleExec,
                                                       Dictionary<int, ThreadEntry> suspended, HashSet<int> blacklist,
                                                       HashSet<int> proven, Action<string> log)
    {
        var result = new List<StageCand>();
        if (suspended.Count == 0)
            return result;
        int mainTid = suspended.Keys.Min();
        var cpuSeconds = new Dictionary<int, double>();
        double hottest = 0;
        foreach (ThreadEntry entry in suspended.Values)
        {
            if (GetThreadTimes(entry.Handle, out FILETIME _, out FILETIME _, out FILETIME kernel, out FILETIME user))
            {
                double cpu = (((long)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) / 1e7 +
                             (((long)user.dwHighDateTime << 32) | user.dwLowDateTime) / 1e7;
                cpuSeconds[entry.Tid] = cpu;
                if (cpu > hottest)
                    hottest = cpu;
            }
        }
        double hotLimit = Math.Max(0.35, hottest * 0.25);
        int maxWaitMs = int.MaxValue;
        if (int.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_MAXWAIT"), out int mw) && mw > 0)
            maxWaitMs = mw;
        int allMode = DefaultAllMode;
        if (int.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_ALL"), out int am) && am > 0)
            allMode = am;
        int maxSlots = allMode > 0 ? 160 : 16;
        if (int.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_SLOTS"), out int ms) && ms > 0)
            maxSlots = ms;
        double idleOverride = 0;
        if (double.TryParse(Environment.GetEnvironmentVariable("ASTOLFO_MAINT_IDLE"), System.Globalization.NumberStyles.Float,
                            System.Globalization.CultureInfo.InvariantCulture, out double idleEnv) && idleEnv > 0)
            idleOverride = idleEnv;
        int skippedModule = 0, skippedHot = 0, skippedOther = 0, skippedInfinite = 0, skippedLong = 0, hotLogged = 0;
        IntPtr stackBuf = Marshal.AllocHGlobal(StackChunkBytes);
        byte[] stackBytes = new byte[StackChunkBytes];
        IntPtr ctx = GetScratchContext();
        try
        {
            foreach (ThreadEntry entry in suspended.Values)
            {
                bool isMain = entry.Tid == mainTid;
                if (blacklist.Contains(entry.Tid) || (isMain && allMode != 1 && allMode != 3) ||
                    (!isMain && allMode == 3))
                {
                    skippedOther++;
                    continue;
                }
                double cpu = cpuSeconds.TryGetValue(entry.Tid, out double c0) ? c0 : 0;
                double idleLimit = allMode >= 5 ? 0.35 : hotLimit;
                if (idleOverride > 0 && allMode >= 5)
                    idleLimit = idleOverride;
                if (allMode == 0 && cpu > idleLimit)
                {
                    skippedHot++;
                    continue;
                }
                for (int i = 0; i < ContextSize; i += 8)
                    Marshal.WriteInt64(ctx, i, 0);
                Marshal.WriteInt32(ctx, 0x30, (int)ContextFull);
                if (!GetThreadContext(entry.Handle, ctx))
                {
                    skippedOther++;
                    continue;
                }
                ulong rip = (ulong)Marshal.ReadInt64(ctx, 0xF8);
                ulong rsp = (ulong)Marshal.ReadInt64(ctx, 0x98);
                ulong workerCtx = (ulong)Marshal.ReadInt64(ctx, 0xB0);
                ulong wfHandle = 0;
                ReadU64(h, workerCtx + 0x38, out wfHandle);
                bool isProven = proven.Contains(entry.Tid);
                uint prot = QueryProtect(h, rip);
                bool inModule = TouchesModuleCode(baseAddr, moduleExec, rip);
                if (inModule)
                    blacklist.Add(entry.Tid);
                bool stackDirty = inModule ||
                                  StackTouchesModuleCode(h, stackBuf, stackBytes, rsp, baseAddr, moduleExec);
                if (stackDirty)
                {
                    blacklist.Add(entry.Tid);
                    skippedModule++;
                    continue;
                }
                if (allMode == 0 && (prot & PageExecuteMask) == 0)
                {
                    skippedOther++;
                    continue;
                }
                bool classified = ClassifyWait(h, ctx, out string waitName, out double remainingMs);
                if (DumpThreads)
                {
                    log($"maint:   dump tid={entry.Tid} cpu={cpu:F2}s rip=0x{rip:x} prot=0x{prot:x} " +
                        $"classified={classified} wait={(classified ? waitName : "-")} rem={remainingMs:F0}ms");
                }
                if (allMode > 0)
                {
                    bool isWorker = classified && waitName == "NtWaitForWorkViaWorkerFactory";
                    if (allMode >= 5)
                    {
                        // Cold non-worker threads whose kernel wait expires inside
                        // the gap are a reliable syscall-return trigger when no
                        // worker-factory work is queued (diag9 window 2 had a single
                        // cold worker that never returned -> tick ran after show).
                        bool finiteOther = classified && !isWorker && !double.IsInfinity(remainingMs) &&
                                           remainingMs <= 1500.0;
                        if (allMode == 7)
                        {
                            // Dedicated trigger mode: only finite non-worker waits.
                            if (!isWorker && !finiteOther)
                                continue;
                            if (isWorker)
                                continue;
                            if (cpu > 1.5)
                            {
                                skippedHot++;
                                continue;
                            }
                        }
                        else if (!isWorker && !finiteOther && !(allMode == 6 && classified && !double.IsInfinity(remainingMs)))
                            continue;
                        // Active worker-factory threads pick up queued engine work
                        // (Lua callbacks, HTTP/compile jobs) on resume; with scripts
                        // busy they run engine code that calls module hooks while the
                        // image is hidden (diag4: 0xC000001d at launch+48.9 with
                        // sUNC loading). Only cold workers are woken: idle ones go
                        // straight back to their wait after the deferred check.
                        if (cpu > idleLimit && !isProven)
                        {
                            skippedHot++;
                            if (hotLogged < 16)
                            {
                                hotLogged++;
                                log($"maint:   skip hot tid={entry.Tid} cpu={cpu:F2}s rip=0x{rip:x} " +
                                    $"ctx=0x{workerCtx:x} wf=0x{wfHandle:x} " +
                                    $"wait={(classified ? $"{waitName}:{remainingMs:F0}ms" : "run")}");
                            }
                            continue;
                        }
                    }
                    result.Add(new StageCand
                    {
                        Entry = entry,
                        Cpu = cpu,
                        Rip = rip,
                        Wait = classified ? $"{waitName}:{remainingMs:F0}ms" : "run",
                        RemainingMs = classified ? remainingMs : double.PositiveInfinity,
                        Worker = isWorker,
                        Proven = isProven,
                        Ctx = workerCtx,
                        Wf = wfHandle
                    });
                    continue;
                }
                if (!classified)
                {
                    skippedOther++;
                    continue;
                }
                if (double.IsInfinity(remainingMs))
                {
                    skippedInfinite++;
                    continue;
                }
                if (remainingMs > maxWaitMs)
                {
                    skippedLong++;
                    continue;
                }
                result.Add(new StageCand
                {
                    Entry = entry,
                    Cpu = cpu,
                    Rip = rip,
                    Wait = $"{waitName}:{remainingMs:F0}ms",
                    RemainingMs = remainingMs
                });
            }
            var ordered = result
                .OrderByDescending(c => c.Worker)
                .ThenBy(c => c.Cpu)
                .ThenBy(c => c.RemainingMs)
                .ThenBy(c => c.Entry.Tid)
                .Take(maxSlots)
                .ToList();
            log($"maint: stage select mode={(allMode > 0 ? "all" + allMode : "staged")} main={mainTid} slots={ordered.Count} candidates={result.Count} " +
                $"module={skippedModule} hot={skippedHot} " +
                $"inf={skippedInfinite} long={skippedLong} other={skippedOther} threads={suspended.Count} " +
                $"hottestCpu={hottest:F2}s hotLimit={hotLimit:F2}s maxWait={maxWaitMs}ms stubs={WaitStubAddrs.Value.Count}");
            foreach (StageCand c in ordered)
                log($"maint:   stage cand tid={c.Entry.Tid} cpu={c.Cpu:F2}s rip=0x{c.Rip:x} ctx=0x{c.Ctx:x} " +
                    $"wf=0x{c.Wf:x} proven={c.Proven} wait={c.Wait}");
            return ordered;
        }
        finally
        {
            Marshal.FreeHGlobal(stackBuf);
        }
    }

    private static void CheckResumedProgress(IntPtr h, ulong baseAddr, (uint Rva, uint Len)[] moduleExec,
                                             Dictionary<int, ThreadEntry> suspended, HashSet<int> proven, double el,
                                             Action<string> log)
    {
        IntPtr ctx = GetScratchContext();
        int logged = 0;
        foreach (ThreadEntry entry in suspended.Values)
        {
            if (!entry.Resumed)
                continue;
            for (int i = 0; i < ContextSize; i += 8)
                Marshal.WriteInt64(ctx, i, 0);
            Marshal.WriteInt32(ctx, 0x30, (int)ContextFull);
            if (!GetThreadContext(entry.Handle, ctx))
                continue;
            ulong rip = (ulong)Marshal.ReadInt64(ctx, 0xF8);
            if (TouchesModuleCode(baseAddr, moduleExec, rip))
            {
                uint prev = SuspendThread(entry.Handle);
                if (prev != 0xFFFFFFFF)
                {
                    entry.Count = 1;
                    entry.Resumed = false;
                    entry.StageFinished = true;
                    entry.Returned = true;
                    log($"maint: EMERGENCY resuspend tid={entry.Tid} entered module code rip=0x{rip:x} at launch+{el:F2}");
                }
                continue;
            }
            if (entry.Returned)
                continue;
            bool leftStub = !IsWaitStubRip(rip);
            bool cpuMoved = false;
            if (!leftStub && GetThreadTimes(entry.Handle, out FILETIME _, out FILETIME _, out FILETIME kernel,
                                            out FILETIME user))
            {
                double cpu = (((long)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) / 1e7 +
                             (((long)user.dwHighDateTime << 32) | user.dwLowDateTime) / 1e7;
                cpuMoved = cpu > entry.CpuAtResume + 0.0005;
            }
            if (leftStub || cpuMoved)
            {
                entry.Returned = true;
                if (entry.IsWorker && proven.Add(entry.Tid))
                    log($"maint: tid={entry.Tid} remembered as proven worker");
                // The syscall return (and Hyperion's process instrumentation
                // callback with the deferred integrity check) has completed as
                // soon as the thread leaves the wait stub. Freeze it right away:
                // a worker that keeps running while the image is hidden can pick
                // up queued script work and call module hooks (diag4 crash).
                bool frozen = false;
                if (Environment.GetEnvironmentVariable("ASTOLFO_MAINT_FREEZE") == "1")
                {
                    uint prev = SuspendThread(entry.Handle);
                    if (prev != 0xFFFFFFFF)
                    {
                        entry.Count = 1;
                        entry.Resumed = false;
                        entry.StageFinished = true;
                        frozen = true;
                    }
                }
                if (logged < 24)
                {
                    logged++;
                    log($"maint: tid={entry.Tid} returned at launch+{el:F2} rip=0x{rip:x} cpuMoved={cpuMoved} frozen={frozen}");
                }
            }
        }
    }

    // ntdll is shared at the same base in every process of the session, so the
    // absolute stub addresses exported here are also the target's stub addresses.
    private static readonly Lazy<Dictionary<string, ulong>> WaitStubAddrs = new(() =>
    {
        var map = new Dictionary<string, ulong>(StringComparer.Ordinal);
        try
        {
            IntPtr ownNtdll = GetModuleHandleW("ntdll.dll");
            foreach (string name in new[] { "NtWaitForAlertByThreadId", "NtWaitForSingleObject",
                                            "NtWaitForMultipleObjects", "NtDelayExecution",
                                            "NtWaitForWorkViaWorkerFactory" })
            {
                IntPtr fn = GetProcAddress(ownNtdll, name);
                if (fn != IntPtr.Zero && ownNtdll != IntPtr.Zero)
                    map[name] = (ulong)fn.ToInt64();
            }
        }
        catch
        {
        }
        return map;
    });

    private static bool IsWaitStubRip(ulong rip)
    {
        foreach (KeyValuePair<string, ulong> kv in WaitStubAddrs.Value)
        {
            if (rip == kv.Value + 0x14)
                return true;
        }
        return false;
    }

    private static bool ReadU64(IntPtr h, ulong addr, out ulong value)
    {
        value = 0;
        if (addr == 0)
            return false;
        IntPtr buf = Marshal.AllocHGlobal(8);
        try
        {
            if (!ReadProcessMemory(h, (IntPtr)(long)addr, buf, (IntPtr)8, out IntPtr got) || got.ToInt64() != 8)
                return false;
            value = (ulong)Marshal.ReadInt64(buf);
            return true;
        }
        finally
        {
            Marshal.FreeHGlobal(buf);
        }
    }

    // Recognises threads that are blocked in an ntdll wait stub (saved RIP is
    // the `ret` right after `syscall`) and reads the wait timeout from the
    // syscall argument (relative 100ns units, negative = relative). Returns
    // true whenever the RIP is a known wait stub; remainingMs stays +inf for
    // infinite/unreadable timeouts.
    private static bool ClassifyWait(IntPtr h, IntPtr ctx, out string waitName, out double remainingMs)
    {
        waitName = string.Empty;
        remainingMs = double.PositiveInfinity;
        ulong rip = (ulong)Marshal.ReadInt64(ctx, 0xF8);
        if (rip == 0)
            return false;
        foreach (KeyValuePair<string, ulong> kv in WaitStubAddrs.Value)
        {
            if (rip == kv.Value + 0x14)
            {
                waitName = kv.Key;
                break;
            }
        }
        if (waitName.Length == 0)
            return false;
        if (waitName == "NtWaitForWorkViaWorkerFactory")
            return true;
        ulong rdx = (ulong)Marshal.ReadInt64(ctx, 0x88);
        ulong rsp = (ulong)Marshal.ReadInt64(ctx, 0x98);
        ulong r8 = (ulong)Marshal.ReadInt64(ctx, 0xB8);
        ulong timeoutPtr;
        switch (waitName)
        {
            case "NtWaitForAlertByThreadId":
            case "NtDelayExecution":
                timeoutPtr = rdx;
                break;
            case "NtWaitForSingleObject":
                timeoutPtr = r8;
                break;
            case "NtWaitForMultipleObjects":
                if (!ReadU64(h, rsp + 0x28, out timeoutPtr))
                    return true;
                break;
            default:
                return true;
        }
        if (timeoutPtr == 0)
            return true;
        if (!ReadU64(h, timeoutPtr, out ulong raw))
            return true;
        long value = unchecked((long)raw);
        if (value == 0)
        {
            remainingMs = 0;
        }
        else if (value < 0)
        {
            remainingMs = -(double)value / 10000.0;
        }
        else
        {
            long now = DateTime.UtcNow.ToFileTimeUtc();
            remainingMs = (value - (double)now) / 10000.0;
        }
        return true;
    }

    // Scratch CONTEXT buffer (single maintenance thread).
    private static IntPtr g_ctx;
    private static IntPtr GetScratchContext()
    {
        if (g_ctx == IntPtr.Zero)
        {
            IntPtr raw = Marshal.AllocHGlobal(ContextSize + 16);
            g_ctx = (IntPtr)(((long)raw + 15) & ~15L);
        }
        return g_ctx;
    }

    private static uint QueryProtect(IntPtr h, ulong addr)
    {
        if (addr == 0)
            return 0;
        if (VirtualQueryEx(h, (IntPtr)(long)addr, out MEMORY_BASIC_INFORMATION64 mbi,
                           (IntPtr)Marshal.SizeOf<MEMORY_BASIC_INFORMATION64>()) == IntPtr.Zero)
            return 0;
        if (mbi.State != MemCommit)
            return 0;
        return mbi.Protect;
    }

    private const int StackScanBytes = 0x40000;
    private const int StackChunkBytes = 0x1000;

    private static bool TouchesModuleCode(ulong baseAddr, (uint Rva, uint Len)[] moduleExec, ulong value)
    {
        if (value < baseAddr)
            return false;
        ulong rva = value - baseAddr;
        foreach ((uint rva0, uint len) in moduleExec)
        {
            if (rva >= rva0 && rva < (ulong)rva0 + len)
                return true;
        }
        return false;
    }

    // Walks the suspended thread's stack outward from RSP looking for any
    // return address into the module's executable sections. Module-owned
    // threads (bridge, watchdog, thread pool) must never be resumed while the
    // module image is hidden: their wakeup would run pristine host bytes as
    // code. Large frames put the module return address well past the first
    // few kilobytes, so the scan covers the whole committed stack region.
    private static bool StackTouchesModuleCode(IntPtr h, IntPtr buf, byte[] bytes, ulong rsp, ulong baseAddr,
                                              (uint Rva, uint Len)[] moduleExec)
    {
        if (rsp == 0 || moduleExec.Length == 0)
            return false;
        int scanned = 0;
        while (scanned < StackScanBytes)
        {
            int chunk = Math.Min(StackChunkBytes, StackScanBytes - scanned);
            IntPtr gotPtr = IntPtr.Zero;
            ReadProcessMemory(h, (IntPtr)(long)(rsp + (ulong)scanned), buf, (IntPtr)chunk, out gotPtr);
            long got = gotPtr.ToInt64();
            if (got <= 0)
                break;
            int usable = (int)Math.Min(got, chunk) & ~7;
            if (usable <= 0)
                break;
            Marshal.Copy(buf, bytes, 0, usable);
            for (int i = 0; i + 8 <= usable; i += 8)
            {
                ulong value = BitConverter.ToUInt64(bytes, i);
                if (TouchesModuleCode(baseAddr, moduleExec, value))
                    return true;
            }
            if (got < chunk)
                break;
            scanned += chunk;
        }
        return false;
    }

    private static void SuspendAll(IntPtr h, int pid, Dictionary<int, ThreadEntry> suspended, Action<string> log)
    {
        var started = Stopwatch.StartNew();
        int quiet = 0;
        for (int round = 0; round < 60 && quiet < 3; round++)
        {
            int added = SweepNewThreads(h, pid, suspended);
            if (added == 0)
            {
                quiet++;
                Thread.Sleep(15);
            }
            else
            {
                quiet = 0;
                Thread.Sleep(2);
            }
        }
        int seen = EnumThreadTids(pid).Length;
        log($"maint: suspended {suspended.Count} of {seen} threads in {started.ElapsedMilliseconds}ms quiet={quiet}");
    }

    private static int SweepNewThreads(IntPtr h, int pid, Dictionary<int, ThreadEntry> suspended, int ignoreTid = 0)
    {
        int added = 0;
        foreach (int tid in EnumThreadTids(pid))
        {
            if (tid == ignoreTid || suspended.ContainsKey(tid))
                continue;
            IntPtr th = OpenThread(ThreadAllAccess, false, (uint)tid);
            if (th == IntPtr.Zero)
                continue;
            uint prev = SuspendThread(th);
            if (prev == 0xFFFFFFFF)
            {
                CloseHandle(th);
                continue;
            }
            suspended[tid] = new ThreadEntry { Tid = tid, Handle = th, Count = (int)prev + 1 };
            added++;
        }
        return added;
    }

    private static void ResumeAll(Dictionary<int, ThreadEntry> suspended)
    {
        foreach (ThreadEntry entry in suspended.Values)
        {
            for (int i = 0; i < entry.Count; i++)
                ResumeThread(entry.Handle);
            CloseHandle(entry.Handle);
        }
        suspended.Clear();
    }

    private static int[] EnumThreadTids(int pid)
    {
        var result = new List<int>();
        IntPtr snap = CreateToolhelp32Snapshot(0x4, 0);
        if (snap == IntPtr.Zero || snap == new IntPtr(-1))
            return Array.Empty<int>();
        try
        {
            var te = new THREADENTRY32 { dwSize = (uint)Marshal.SizeOf<THREADENTRY32>() };
            if (Thread32First(snap, ref te))
            {
                do
                {
                    if (te.th32OwnerProcessID == (uint)pid)
                        result.Add((int)te.th32ThreadID);
                } while (Thread32Next(snap, ref te));
            }
        }
        finally
        {
            CloseHandle(snap);
        }
        return result.ToArray();
    }

    // The module resolves its IAT and runs constructors after the injector's
    // snapshot, so the bytes shown after a gap must be the live ones captured
    // while the threads were suspended, not a pre-initialisation image.
    private static bool CaptureLiveRanges(IntPtr h, ulong baseAddr, HideRange[] ranges, Action<string>? log)
    {
        foreach (HideRange range in ranges)
        {
            byte[] live = new byte[range.Pristine.Length];
            IntPtr buf = Marshal.AllocHGlobal(live.Length);
            try
            {
                if (!ReadProcessMemory(h, (IntPtr)(long)(baseAddr + range.Rva), buf, (IntPtr)live.Length, out IntPtr read) ||
                    read.ToInt64() != live.Length)
                {
                    log?.Invoke($"maint: live capture failed rva=0x{range.Rva:x} err={Marshal.GetLastWin32Error()}");
                    return false;
                }
                Marshal.Copy(buf, live, 0, live.Length);
            }
            finally
            {
                Marshal.FreeHGlobal(buf);
            }
            range.Module = live;
        }
        return true;
    }

    private static bool WriteRanges(IntPtr h, ulong baseAddr, HideRange[] ranges, bool show, Action<string>? log)
    {
        bool allOk = true;
        foreach (HideRange range in ranges)
        {
            byte[] data = show ? range.Module : range.Pristine;
            ulong start = baseAddr + range.Rva;
            ulong end = start + (ulong)data.Length;
            var segments = new List<(ulong Addr, ulong Len, uint Prot)>();
            ulong cur = start;
            while (cur < end)
            {
                if (VirtualQueryEx(h, (IntPtr)(long)cur, out MEMORY_BASIC_INFORMATION64 mbi,
                                   (IntPtr)Marshal.SizeOf<MEMORY_BASIC_INFORMATION64>()) == IntPtr.Zero)
                    break;
                ulong regionEnd = mbi.BaseAddress + mbi.RegionSize;
                ulong segEnd = Math.Min(regionEnd, end);
                if (segEnd <= cur)
                    break;
                segments.Add((cur, segEnd - cur, mbi.Protect));
                cur = segEnd;
            }
            if (cur < end)
            {
                log?.Invoke($"maint: VQ failed rva=0x{range.Rva:x} cur=0x{cur:x}");
                allOk = false;
                continue;
            }
            foreach ((ulong addr, ulong len, uint prot) in segments)
            {
                if (!VirtualProtectEx(h, (IntPtr)(long)addr, (IntPtr)(long)len, PageReadWrite, out uint old))
                    log?.Invoke($"maint: VPEx rw failed rva=0x{range.Rva:x} err={Marshal.GetLastWin32Error()}");
            }
            bool wrote = WriteProcessMemory(h, (IntPtr)(long)start, data, (IntPtr)data.Length, out IntPtr written)
                         && written.ToInt64() == data.Length;
            int werr = wrote ? 0 : Marshal.GetLastWin32Error();
            foreach ((ulong addr, ulong len, uint prot) in segments)
            {
                if (!VirtualProtectEx(h, (IntPtr)(long)addr, (IntPtr)(long)len, prot, out _))
                    log?.Invoke($"maint: VPEx restore failed rva=0x{range.Rva:x} prot=0x{prot:x} err={Marshal.GetLastWin32Error()}");
            }
            if (!wrote)
            {
                log?.Invoke($"maint: WriteProcessMemory failed rva=0x{range.Rva:x} err={werr}");
                allOk = false;
            }
        }
        return allOk;
    }

    // Creates a tiny suspended thread in the target whose only code is a
    // self-contained NtDelayExecution(-1ms) loop in a private allocation
    // outside the hidden image. Resuming it during the hidden gap produces
    // kernel->user syscall returns (triggering Hyperion's process
    // instrumentation callback) without ever running engine code or module
    // hooks, which is what crashed when script workers were woken while busy.
    private static IntPtr CreateSyscallStubThread(IntPtr h, Action<string> log, out ulong codeAddr, out int tid)
    {
        codeAddr = 0;
        tid = 0;
        IntPtr delay = GetProcAddress(GetModuleHandleW("ntdll.dll"), "NtDelayExecution");
        if (delay == IntPtr.Zero)
        {
            log($"maint: stub ntdll!NtDelayExecution not found err={Marshal.GetLastWin32Error()}");
            return IntPtr.Zero;
        }
        ulong delayAddr = (ulong)delay.ToInt64();
        IntPtr mem = VirtualAllocEx(h, IntPtr.Zero, (IntPtr)0x1000, 0x3000, 0x40);
        if (mem == IntPtr.Zero)
        {
            log($"maint: stub VirtualAllocEx failed err={Marshal.GetLastWin32Error()}");
            return IntPtr.Zero;
        }
        ulong counterAddr = (ulong)mem.ToInt64() + 0x200;
        var code = new List<byte>
        {
            0x48, 0x83, 0xEC, 0x28,                                     // sub rsp, 0x28
            0x48, 0xC7, 0x44, 0x24, 0x20, 0xF0, 0xD8, 0xFF, 0xFF,       // mov qword [rsp+0x20], -10000 (1ms)
            0x33, 0xC9,                                                 // xor ecx, ecx (Alertable = FALSE)
            0x48, 0x8D, 0x54, 0x24, 0x20,                               // lea rdx, [rsp+0x20]
            0x49, 0xB8                                                  // mov r8, imm64
        };
        code.AddRange(BitConverter.GetBytes(counterAddr));
        code.AddRange(new byte[] { 0x49, 0xFF, 0x00, 0x48, 0xB8 });   // inc qword [r8]; mov rax, imm64
        code.AddRange(BitConverter.GetBytes(delayAddr));
        code.AddRange(new byte[] { 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x28 }); // call rax; add rsp, 0x28
        int endOff = code.Count + 2;
        code.Add(0xEB);                                                 // jmp rel8 -> offset 0 (loop start)
        code.Add(unchecked((byte)(sbyte)(-endOff)));
        code.Add(0xCC);
        byte[] stub = code.ToArray();
        bool wrote = WriteProcessMemory(h, mem, stub, (IntPtr)stub.Length, out IntPtr written)
                     && written.ToInt64() == stub.Length;
        if (!wrote)
        {
            log($"maint: stub WriteProcessMemory failed err={Marshal.GetLastWin32Error()}");
            VirtualFreeEx(h, mem, IntPtr.Zero, 0x8000);
            return IntPtr.Zero;
        }
        IntPtr th = CreateRemoteThread(h, IntPtr.Zero, 0, mem, IntPtr.Zero, 0x4, out uint createdTid);
        if (th == IntPtr.Zero)
        {
            log($"maint: stub CreateRemoteThread failed err={Marshal.GetLastWin32Error()}");
            VirtualFreeEx(h, mem, IntPtr.Zero, 0x8000);
            return IntPtr.Zero;
        }
        codeAddr = (ulong)mem.ToInt64();
        tid = (int)createdTid;
        log($"maint: stub thread created tid={tid} mem=0x{codeAddr:x} delay=0x{delayAddr:x} bytes={stub.Length}");
        return th;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct FILETIME
    {
        public uint dwLowDateTime;
        public uint dwHighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MEMORY_BASIC_INFORMATION64
    {
        public ulong BaseAddress;
        public ulong AllocationBase;
        public uint AllocationProtect;
        public uint __alignment1;
        public ulong RegionSize;
        public uint State;
        public uint Protect;
        public uint Type;
        public uint __alignment2;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct THREADENTRY32
    {
        public uint dwSize;
        public uint cntUsage;
        public uint th32ThreadID;
        public uint th32OwnerProcessID;
        public int tpBasePri;
        public int tpDeltaPri;
        public uint dwFlags;
    }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern IntPtr GetModuleHandleW(string moduleName);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Ansi, ExactSpelling = true)]
    private static extern IntPtr GetProcAddress(IntPtr module, string procName);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr OpenProcess(uint access, bool inherit, int pid);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr handle);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetProcessTimes(IntPtr process, out FILETIME creation, out FILETIME exit,
                                               out FILETIME kernel, out FILETIME user);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetThreadTimes(IntPtr thread, out FILETIME creation, out FILETIME exit,
                                              out FILETIME kernel, out FILETIME user);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint pid);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool Thread32First(IntPtr snapshot, ref THREADENTRY32 entry);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool Thread32Next(IntPtr snapshot, ref THREADENTRY32 entry);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr OpenThread(uint access, bool inherit, uint tid);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern uint SuspendThread(IntPtr thread);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern uint ResumeThread(IntPtr thread);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetThreadContext(IntPtr thread, IntPtr context);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool ReadProcessMemory(IntPtr process, IntPtr address, IntPtr buffer, IntPtr size,
                                                 out IntPtr read);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer, IntPtr size,
                                                  out IntPtr written);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr VirtualQueryEx(IntPtr process, IntPtr address,
                                                out MEMORY_BASIC_INFORMATION64 info, IntPtr length);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool VirtualProtectEx(IntPtr process, IntPtr address, IntPtr size, uint newProtect,
                                                out uint oldProtect);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, IntPtr size, uint allocationType,
                                                uint protect);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool VirtualFreeEx(IntPtr process, IntPtr address, IntPtr size, uint freeType);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr CreateRemoteThread(IntPtr process, IntPtr threadAttributes, uint stackSize,
                                                    IntPtr startAddress, IntPtr parameter, uint creationFlags,
                                                    out uint threadId);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool TerminateThread(IntPtr thread, uint exitCode);
}

