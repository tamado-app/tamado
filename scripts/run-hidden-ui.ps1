param(
    [ValidateSet('UiTests', 'Memory', 'Sheet', 'Idle', 'SetupShot')][string]$Mode = 'UiTests',
    [int]$Cycles = 200,
    [string]$OutputLog = '',
    [ValidateSet('ru', 'en')][string]$Lang = 'ru',
    [switch]$Child,
    [string]$DesktopName = ''
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
if (!$OutputLog) { $OutputLog = Join-Path $repoRoot "build/hidden-$Mode.log" }
$OutputLog = [IO.Path]::GetFullPath($OutputLog)
New-Item -ItemType Directory -Force (Split-Path -Parent $OutputLog) | Out-Null

Add-Type @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
public static class TamadoHiddenDesktop {
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct Startup {
  public int cb; public string reserved,desktop,title;
  public uint x,y,width,height,charsX,charsY,fill,flags;
  public ushort show,reservedSize; public IntPtr reservedBytes,input,output,error;
 }
 [StructLayout(LayoutKind.Sequential)] struct ProcessInfo { public IntPtr process,thread; public uint pid,tid; }
 [StructLayout(LayoutKind.Sequential)] struct BasicLimits {
  public long processTime,jobTime; public uint flags;
  public UIntPtr minimum,maximum; public uint active; public UIntPtr affinity;
  public uint priority,scheduling;
 }
 [StructLayout(LayoutKind.Sequential)] struct IoCounters { public ulong readOps,writeOps,otherOps,readBytes,writeBytes,otherBytes; }
 [StructLayout(LayoutKind.Sequential)] struct JobLimits {
  public BasicLimits basic; public IoCounters io;
  public UIntPtr processMemory,jobMemory,peakProcessMemory,peakJobMemory;
 }
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr CreateDesktop(string name,IntPtr device,IntPtr devmode,uint flags,uint access,IntPtr security);
 [DllImport("user32.dll",SetLastError=true)] static extern bool CloseDesktop(IntPtr desktop);
 [DllImport("user32.dll")] static extern IntPtr GetThreadDesktop(uint thread);
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool GetUserObjectInformation(IntPtr handle,int index,StringBuilder buffer,int length,out int needed);
 [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool CreateProcess(string application,StringBuilder command,IntPtr processSecurity,IntPtr threadSecurity,bool inherit,uint flags,IntPtr environment,string directory,ref Startup startup,out ProcessInfo process);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr CreateJobObject(IntPtr security,string name);
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool SetInformationJobObject(IntPtr job,int kind,ref JobLimits limits,int size);
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool AssignProcessToJobObject(IntPtr job,IntPtr process);
 [DllImport("kernel32.dll",SetLastError=true)] static extern uint ResumeThread(IntPtr thread);
 [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle,uint milliseconds);
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool GetExitCodeProcess(IntPtr process,out uint result);
 [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process,uint code);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string cls,string title);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window,out uint pid);
 [DllImport("user32.dll")] static extern bool PostMessage(IntPtr window,uint message,IntPtr wparam,IntPtr lparam);
 public static bool CloseController(int pid) {
  uint owner; IntPtr window=FindWindow("Tamado_ControllerWindow",null);
  if(window==IntPtr.Zero) return false;
  GetWindowThreadProcessId(window,out owner);
  return owner==(uint)pid && PostMessage(window,0x10,IntPtr.Zero,IntPtr.Zero);
 }
 public static string CurrentName() {
  var text=new StringBuilder(256); int needed;
  if(!GetUserObjectInformation(GetThreadDesktop(GetCurrentThreadId()),2,text,text.Capacity*2,out needed)) throw new Win32Exception();
  return text.ToString();
 }
 public static int Run(string name,string executable,string arguments,string directory) {
  // No SwitchDesktop call exists: the input desktop remains untouched.
  IntPtr desktop=CreateDesktop(name,IntPtr.Zero,IntPtr.Zero,0,0x1ff,IntPtr.Zero);
  if(desktop==IntPtr.Zero) throw new Win32Exception();
  IntPtr job=IntPtr.Zero; var process=new ProcessInfo(); bool ended=false;
  try {
   job=CreateJobObject(IntPtr.Zero,null); if(job==IntPtr.Zero) throw new Win32Exception();
   var limits=new JobLimits(); limits.basic.flags=0x2000; // Kill every child if launcher exits.
   if(!SetInformationJobObject(job,9,ref limits,Marshal.SizeOf<JobLimits>())) throw new Win32Exception();
   var startup=new Startup(); startup.cb=Marshal.SizeOf<Startup>(); startup.desktop="WinSta0\\"+name; startup.flags=1; startup.show=0;
   if(!CreateProcess(executable,new StringBuilder("\""+executable+"\" "+arguments),IntPtr.Zero,IntPtr.Zero,false,0x08000004,IntPtr.Zero,directory,ref startup,out process)) throw new Win32Exception();
   if(!AssignProcessToJobObject(job,process.process)) throw new Win32Exception();
   if(ResumeThread(process.thread)==0xffffffff) throw new Win32Exception();
   if(WaitForSingleObject(process.process,600000)!=0) throw new TimeoutException("Hidden UI check exceeded ten minutes.");
   uint code; if(!GetExitCodeProcess(process.process,out code)) throw new Win32Exception();
   ended=true; return unchecked((int)code);
  } finally {
   if(process.process!=IntPtr.Zero) { if(!ended) TerminateProcess(process.process,1); CloseHandle(process.process); }
   if(process.thread!=IntPtr.Zero) CloseHandle(process.thread);
   if(job!=IntPtr.Zero) CloseHandle(job);
   CloseDesktop(desktop);
  }
 }
}
'@

if ($Child) {
    if (!$DesktopName.StartsWith('Tamado.Hidden.') -or [TamadoHiddenDesktop]::CurrentName() -ne $DesktopName) {
        throw 'Refusing GUI checks outside the dedicated hidden desktop.'
    }
    "Hidden desktop verified: $DesktopName" | Set-Content -LiteralPath $OutputLog
    if ($Mode -eq 'UiTests') {
        & ctest --test-dir (Join-Path $repoRoot 'build/release') --output-on-failure --parallel 6 *>> $OutputLog
    } elseif ($Mode -eq 'Idle') {
        # Real process with every module, sampled after warm-up; the hidden desktop has no taskbar, so the
        # capsule itself is not drawn. A portable copy: the installed Tamado and its settings stay untouched
        # (but the measurement needs the installed copy closed: there is one instance per session).
        $dir = Join-Path $repoRoot 'build/idle'
        if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
        New-Item -ItemType Directory -Force (Join-Path $dir 'data') | Out-Null
        Copy-Item (Join-Path $repoRoot 'build/release/Tamado.exe') $dir
        Set-Content (Join-Path $dir 'tamado.portable') 'idle measurement'
        # AI limits and update checks off: no network and no external CLI during the measurement.
        Set-Content (Join-Path $dir 'data/config.json') '{ "aiQuotas": { "enabled": false }, "updates": { "checkDaily": false } }'
        $app = Start-Process -FilePath (Join-Path $dir 'Tamado.exe') -PassThru
        Start-Sleep -Seconds 12; $app.Refresh()
        if ($app.HasExited) { 'Idle: Tamado.exe exited at once (is another copy running?)' | Out-File -LiteralPath $OutputLog -Append; exit 1 }
        $cpu0 = $app.TotalProcessorTime.TotalMilliseconds
        Start-Sleep -Seconds 30; $app.Refresh(); $cpu1 = $app.TotalProcessorTime.TotalMilliseconds
        $core = ($cpu1 - $cpu0) / 30000 * 100
        $privateWs = (Get-CimInstance Win32_PerfRawData_PerfProc_Process -Filter "IDProcess=$($app.Id)").WorkingSetPrivate
        "Idle real process: PrivateWS={3:N2} MiB (Task Manager), WS={0:N2} MiB, Private={1:N2} MiB, CPU={2:N3}% of one core over 30 s" -f ($app.WorkingSet64/1MB), ($app.PrivateMemorySize64/1MB), $core, ($privateWs/1MB) | Out-File -LiteralPath $OutputLog -Append
        # The way the installer asks: WM_CLOSE to the controller window, then wait for the process.
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $sent = [TamadoHiddenDesktop]::CloseController($app.Id)
        $ended = $app.WaitForExit(12000)
        "Exit: closeSent=$sent, ended=$ended, $($watch.ElapsedMilliseconds) ms, code=$($app.ExitCode)" | Out-File -LiteralPath $OutputLog -Append
        if (!$ended) { Stop-Process -Id $app.Id -Force; exit 1 }
        exit 0
    } elseif ($Mode -eq 'Sheet') {
        $partsDir = if ($Lang -eq 'en') { Join-Path $repoRoot 'build/review/en/parts' } else { Join-Path $repoRoot 'build/review/parts' }
        & (Join-Path $repoRoot 'build/release/Tamado_Stage6Tests.exe') --sheet $partsDir --lang $Lang *>> $OutputLog
    } elseif ($Mode -eq 'SetupShot') {
        $shotDir = if ($Lang -eq 'en') { Join-Path $repoRoot 'build/review/en' } else { Join-Path $repoRoot 'build/review' }
        New-Item -ItemType Directory -Force $shotDir | Out-Null
        $exe = Join-Path $repoRoot 'build/release/TamadoSetup.exe'
        foreach ($pair in @(
            @('configure',  (Join-Path $shotDir 'installer.png')),
            @('installing', (Join-Path $shotDir 'installer-installing.png')),
            @('done',       (Join-Path $shotDir 'installer-done.png'))
        )) {
            $p = Start-Process -FilePath $exe -ArgumentList @('--lang', $Lang, '--screenshot', $pair[1], '--screenshot-stage', $pair[0]) -Wait -PassThru
            if ($p.ExitCode -ne 0) { exit $p.ExitCode }
        }
        exit 0
    } else {
        & (Join-Path $repoRoot 'build/release/Tamado.exe') --benchmark-memory --cycles $Cycles | Out-File -LiteralPath $OutputLog -Append
    }
    exit $LASTEXITCODE
}

$DesktopName = 'Tamado.Hidden.' + [guid]::NewGuid().ToString('N')
$pwshPath = (Get-Process -Id $PID).Path
$arguments = '-NoProfile -File "' + $PSCommandPath + '" -Mode ' + $Mode + ' -Cycles ' + $Cycles +
    ' -Lang ' + $Lang + ' -OutputLog "' + $OutputLog + '" -Child -DesktopName ' + $DesktopName
$result = [TamadoHiddenDesktop]::Run($DesktopName,$pwshPath,$arguments,$repoRoot)
if (Test-Path -LiteralPath $OutputLog) { Get-Content -LiteralPath $OutputLog -Tail 30 }
exit $result
