$ErrorActionPreference = 'SilentlyContinue'

Get-Process -Name 'ClipboardFirstSaver' | Stop-Process -Force
Remove-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'ClipboardFirstSaverNative'
Remove-Item -LiteralPath (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\ClipboardFirstSaver.lnk') -Force
Remove-Item -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\ClipboardFirstSaver' -Recurse -Force

$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
Start-Process -FilePath 'cmd.exe' -ArgumentList "/c ping 127.0.0.1 -n 2 >nul & rmdir /s /q `"$dir`"" -WindowStyle Hidden
