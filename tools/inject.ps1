# Simple LoadLibrary injector.
# Usage: powershell -ExecutionPolicy Bypass -File tools\inject.ps1 -Dll "C:\path\to\file.dll" [-Process Mining-Win64-Shipping]
param(
    [Parameter(Mandatory = $true)][string]$Dll,
    [string]$Process = "Mining-Win64-Shipping"
)

$ErrorActionPreference = 'Stop'
$Dll = (Resolve-Path $Dll).Path

$proc = Get-Process $Process -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $proc) { throw "Process '$Process' is not running." }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Inj {
    [DllImport("kernel32", SetLastError=true)] static extern IntPtr OpenProcess(uint a, bool i, int pid);
    [DllImport("kernel32", SetLastError=true)] static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr a, UIntPtr s, uint t, uint p);
    [DllImport("kernel32", SetLastError=true)] static extern bool WriteProcessMemory(IntPtr h, IntPtr a, byte[] b, UIntPtr s, out UIntPtr w);
    [DllImport("kernel32", SetLastError=true)] static extern IntPtr GetModuleHandle(string n);
    [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr m, string n);
    [DllImport("kernel32", SetLastError=true)] static extern IntPtr CreateRemoteThread(IntPtr h, IntPtr a, UIntPtr s, IntPtr f, IntPtr p, uint c, IntPtr id);
    [DllImport("kernel32")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32")] static extern bool GetExitCodeThread(IntPtr h, out uint c);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    public static string Inject(int pid, string dll) {
        IntPtr hp = OpenProcess(0x1F0FFF, false, pid);
        if (hp == IntPtr.Zero) return "OpenProcess failed: " + Marshal.GetLastWin32Error();
        byte[] path = Encoding.Unicode.GetBytes(dll + "\0");
        IntPtr mem = VirtualAllocEx(hp, IntPtr.Zero, (UIntPtr)path.Length, 0x3000, 0x04);
        UIntPtr w;
        WriteProcessMemory(hp, mem, path, (UIntPtr)path.Length, out w);
        IntPtr ll = GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW");
        IntPtr th = CreateRemoteThread(hp, IntPtr.Zero, UIntPtr.Zero, ll, mem, 0, IntPtr.Zero);
        if (th == IntPtr.Zero) { CloseHandle(hp); return "CreateRemoteThread failed: " + Marshal.GetLastWin32Error(); }
        WaitForSingleObject(th, 10000);
        uint code; GetExitCodeThread(th, out code);
        CloseHandle(th); CloseHandle(hp);
        return code != 0 ? "OK" : "LoadLibrary returned NULL (DLL failed to load in target)";
    }
}
'@

$result = [Inj]::Inject($proc.Id, $Dll)
"Inject $([IO.Path]::GetFileName($Dll)) -> $($proc.ProcessName) ($($proc.Id)): $result"
