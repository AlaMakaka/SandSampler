# Прохождение мастера установщика SandSampler с фотофиксацией страниц.
#
# Зачем отдельный файл: в инлайновых командах кириллица иногда искажается
# при передаче, а здесь подписи кнопок («Далее», «Установить», «Готово»)
# хранятся в UTF-8-файле и читаются корректно.
#
# Логика:
#   1. находим окно мастера;
#   2. снимаем его область с экрана (PrintWindow с темой мастера не работает);
#   3. печатаем видимые тексты — по ним видно, какая именно страница снята;
#   4. кликаем по кнопке настоящей мышью: BM_CLICK страницу не переключает.
#
# Курсор перед снимком уводится в угол: иначе кнопка подсвечивается
# и на скриншоте виден «наведённый» вид.

[CmdletBinding()]
param(
    [string]$OutDir = 'D:\pesochnica\sand-sampler\docs\installer',
    [string]$Exe = 'D:\pesochnica\sand-sampler\dist\SandSampler-1.0.0-Setup.exe',
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Drawing, System.Windows.Forms -TypeDefinition @'
using System;
using System.Text;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Collections.Generic;

public class Wizard {
  public delegate bool Proc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(Proc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, Proc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint c, IntPtr e);

  public struct RECT { public int L, T, R, B; }
  public static IntPtr Hwnd = IntPtr.Zero;
  public static string Title = "";
  public static void MakeDpiAware() { SetProcessDPIAware(); }

  public static string Find() {
    Hwnd = IntPtr.Zero; Title = "";
    EnumWindows((h, l) => {
      if (!IsWindowVisible(h)) return true;
      var c = new StringBuilder(120); GetClassName(h, c, 120);
      if (c.ToString() != "#32770") return true;
      var t = new StringBuilder(300); GetWindowText(h, t, 300);
      if (t.ToString().Contains("SandSampler")) { Hwnd = h; Title = t.ToString(); return false; }
      return true;
    }, IntPtr.Zero);
    return Hwnd == IntPtr.Zero ? "none" : Title;
  }

  public static List<string> Texts() {
    var res = new List<string>();
    if (Hwnd == IntPtr.Zero) return res;
    EnumChildWindows(Hwnd, (h, l) => {
      var t = new StringBuilder(600); GetWindowText(h, t, 600);
      if (t.Length > 0) res.Add(t.ToString());
      return true;
    }, IntPtr.Zero);
    return res;
  }

  public static string Click(string[] candidates) {
    IntPtr target = IntPtr.Zero;
    foreach (var cand in candidates) {
      EnumChildWindows(Hwnd, (h, l) => {
        var c = new StringBuilder(60); GetClassName(h, c, 60);
        if (c.ToString() != "Button") return true;
        var t = new StringBuilder(200); GetWindowText(h, t, 200);
        if (t.ToString().Replace("&", "").Contains(cand)) { target = h; return false; }
        return true;
      }, IntPtr.Zero);
      if (target != IntPtr.Zero) break;
    }
    if (target == IntPtr.Zero) return "no-button";

    RECT r; GetWindowRect(target, out r);
    int cx = (r.L + r.R) / 2, cy = (r.T + r.B) / 2;
    SetForegroundWindow(Hwnd);
    System.Threading.Thread.Sleep(150);
    SetCursorPos(cx, cy);
    System.Threading.Thread.Sleep(120);
    mouse_event(0x0002, 0, 0, 0, IntPtr.Zero);   // left down
    System.Threading.Thread.Sleep(60);
    mouse_event(0x0004, 0, 0, 0, IntPtr.Zero);   // left up
    return "clicked";
  }

  public static string Snap(string path) {
    // Курсор уводим в угол окна, чтобы кнопка не была подсвечена.
    RECT r0; GetWindowRect(Hwnd, out r0);
    SetCursorPos(r0.L + 5, r0.T + 5);
    System.Threading.Thread.Sleep(120);
    RECT r; GetWindowRect(Hwnd, out r);
    int w = r.R - r.L, h = r.B - r.T;
    if (w <= 0 || h <= 0) return "bad-rect";
    using (var bmp = new Bitmap(w, h)) {
      using (var g = Graphics.FromImage(bmp)) { g.CopyFromScreen(r.L, r.T, 0, 0, new Size(w, h)); }
      bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
    }
    return w + "x" + h;
  }
}
'@

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Без DPI-awareness координаты окна и курсора расходятся на экранах с
# масштабом 125 %: клик уходит мимо кнопки.
[Wizard]::MakeDpiAware() | Out-Null

if (-not $NoLaunch) {
    # Запуск с повторами: установщик требует прав администратора, и Windows
    # иногда отклоняет запрос UAC сам. Четыре попытки покрывают этот случай.
    $started = $false
    for ($attempt = 1; $attempt -le 4 -and -not $started; $attempt++) {
        try {
            $proc = Start-Process -FilePath $Exe -PassThru
            Write-Host ("запуск: попытка {0}, pid={1}" -f $attempt, $proc.Id)
            Start-Sleep -Milliseconds 1800
            if ([Wizard]::Find() -ne 'none') { $started = $true }
        } catch {
            Write-Host ("   ошибка запуска: " + $_.Exception.Message)
            Start-Sleep -Milliseconds 1500
        }
    }
    if (-not $started) { Write-Host 'мастер не запустился'; exit 1 }
}

$next = @('Далее', 'Установить', 'Готово', 'Next', 'Install', 'Finish')

# Скриншоты для релиза делаем на русском: заранее отмечаем «Русский»,
# чтобы результат не зависел от языка, унаследованного из прежних запусков.
if ([Wizard]::Find() -ne 'none') {
    Write-Host ("выбор русского: " + [Wizard]::Click(@('Русский')))
    Start-Sleep -Milliseconds 500
}

function Shoot([string]$file, [string[]]$click, [int]$delayMs) {
    $title = [Wizard]::Find()
    if ($title -eq 'none') { Write-Host ("{0}: окна нет" -f $file); return }
    $size = [Wizard]::Snap((Join-Path $OutDir $file))
    $texts = ([Wizard]::Texts() | Where-Object { $_.Length -gt 12 } | Select-Object -First 2) -join ' // '
    Write-Host ("{0}: снимок {1} :: {2}" -f $file, $size, $texts)
    if ($click.Count -gt 0) {
        Write-Host ("   клик: " + [Wizard]::Click($click))
        Start-Sleep -Milliseconds $delayMs
    }
}

# 1. Страница языка
Shoot '01-language.png'  $next 1400
# 2. Приветствие
Shoot '02-welcome.png'   $next 1400
# 3. Папка установки
Shoot '03-directory.png' $next 700
# 4. Процесс установки (снимаем сразу после старта, пока идёт копирование)
Shoot '04-progress.png'  @()   0
Start-Sleep -Milliseconds 2500
# 5. Завершение
Shoot '05-finish.png'    @()   0

Write-Host "`nготово"