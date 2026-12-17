# Samples the peak level of the Windows audio sessions of one executable (by its
# full path) on the default render device, every -IntervalMs, and prints one JSON
# line per sample: {"tick": GetTickCount64, "peak": max session peak, "pids": [...]}.
# Reads only; changes no volume or device. Used by scripts/tab_volume_smoke.py to
# measure what a Sol test build actually plays, apart from every other app.
param([Parameter(Mandatory)][string]$ExecutablePath,
      [int]$DurationMs = 60000,
      [int]$IntervalMs = 50)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace SolAudioMeter {
  [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IMMDeviceEnumerator {
    int EnumAudioEndpoints(int dataFlow, int stateMask, out IntPtr devices);
    int GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice device);
  }
  [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IMMDevice {
    int Activate(ref Guid iid, int clsCtx, IntPtr activationParams, [MarshalAs(UnmanagedType.IUnknown)] out object instance);
  }
  [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IAudioSessionManager2 {
    int GetAudioSessionControl(IntPtr sessionGuid, int flags, out IntPtr control);
    int GetSimpleAudioVolume(IntPtr sessionGuid, int flags, out IntPtr volume);
    int GetSessionEnumerator(out IAudioSessionEnumerator sessions);
  }
  [ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IAudioSessionEnumerator {
    int GetCount(out int count);
    int GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
  }
  [ComImport, Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IAudioSessionControl2 {
    int GetState(out int state);
    int GetDisplayName(out IntPtr name);
    int SetDisplayName(IntPtr name, IntPtr context);
    int GetIconPath(out IntPtr path);
    int SetIconPath(IntPtr path, IntPtr context);
    int GetGroupingParam(out Guid param);
    int SetGroupingParam(ref Guid param, IntPtr context);
    int RegisterAudioSessionNotification(IntPtr notifications);
    int UnregisterAudioSessionNotification(IntPtr notifications);
    int GetSessionIdentifier(out IntPtr id);
    int GetSessionInstanceIdentifier(out IntPtr id);
    int GetProcessId(out uint pid);
  }
  [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IAudioMeterInformation {
    int GetPeakValue(out float peak);
  }
  [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
  class MMDeviceEnumerator {}

  public static class Meter {
    [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool QueryFullProcessImageNameW(IntPtr process, uint flags, StringBuilder name, ref uint size);
    static readonly Dictionary<uint, string> paths = new Dictionary<uint, string>();
    static string PathOf(uint pid) {
      string known;
      if (paths.TryGetValue(pid, out known)) return known;
      string path = "";
      IntPtr process = OpenProcess(0x1000, false, pid);  // PROCESS_QUERY_LIMITED_INFORMATION
      if (process != IntPtr.Zero) {
        var name = new StringBuilder(1024); uint size = 1024;
        if (QueryFullProcessImageNameW(process, 0, name, ref size)) path = name.ToString();
        CloseHandle(process);
      }
      paths[pid] = path;
      return path;
    }
    public static void Run(string executable, int durationMs, int intervalMs) {
      var enumerator = (IMMDeviceEnumerator)new MMDeviceEnumerator();
      IMMDevice device;
      Marshal.ThrowExceptionForHR(enumerator.GetDefaultAudioEndpoint(0 /* eRender */, 1 /* eMultimedia */, out device));
      var iid = typeof(IAudioSessionManager2).GUID;
      object instance;
      Marshal.ThrowExceptionForHR(device.Activate(ref iid, 23 /* CLSCTX_ALL */, IntPtr.Zero, out instance));
      var manager = (IAudioSessionManager2)instance;
      ulong end = GetTickCount64() + (ulong)durationMs;
      while (GetTickCount64() < end) {
        IAudioSessionEnumerator sessions;
        float peak = 0; var pids = new List<uint>();
        if (manager.GetSessionEnumerator(out sessions) == 0) {
          int count; sessions.GetCount(out count);
          for (int i = 0; i < count; ++i) {
            object session;
            if (sessions.GetSession(i, out session) != 0) continue;
            uint pid;
            if (((IAudioSessionControl2)session).GetProcessId(out pid) != 0 || pid == 0) continue;
            if (!string.Equals(PathOf(pid), executable, StringComparison.OrdinalIgnoreCase)) continue;
            float value;
            if (((IAudioMeterInformation)session).GetPeakValue(out value) == 0 && value > peak) peak = value;
            pids.Add(pid);
          }
        }
        Console.WriteLine("{\"tick\":" + GetTickCount64() + ",\"peak\":" + peak.ToString("R", System.Globalization.CultureInfo.InvariantCulture) +
                          ",\"pids\":[" + string.Join(",", pids) + "]}");
        System.Threading.Thread.Sleep(intervalMs);
      }
    }
  }
}
'@
[SolAudioMeter.Meter]::Run((Resolve-Path -LiteralPath $ExecutablePath).Path, $DurationMs, $IntervalMs)
