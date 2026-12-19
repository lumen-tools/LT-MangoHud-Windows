Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma

!define APPNAME   "LT MangoHud Windows"
!define VERSION   "1.10.0"
!define EXE       "LTMangoHudWindows.exe"
!define STARTEXE  "LTMangoHudStart.exe"
!define CERTNAME  "CN=LT MangoHud Windows local signing (lumen-tools)"
!define UNINSTKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\LT MangoHud Windows"
!define OLDKEY    "Software\Microsoft\Windows\CurrentVersion\Uninstall\MangoHud Overlay"

!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"
!include "nsDialogs.nsh"

Name "${APPNAME}"
OutFile "LT MangoHud Windows Setup.exe"
InstallDir "$PROGRAMFILES64\${APPNAME}"
RequestExecutionLevel admin
BrandingText "${APPNAME} ${VERSION}"

VIProductVersion "1.10.0.0"
VIAddVersionKey "ProductName" "${APPNAME}"
VIAddVersionKey "FileDescription" "${APPNAME} Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "MIT (based on MangoHud)"

!define MUI_ICON   "app.ico"
!define MUI_UNICON "app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "This will install ${APPNAME}: a SteamOS-style performance overlay for Windows.$\r$\n$\r$\nNothing is injected into games. The overlay is a separate window on top of the game.$\r$\n$\r$\nClick Next to continue."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION StartApp
!define MUI_FINISHPAGE_RUN_TEXT "Start ${APPNAME}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "license.txt"
!insertmacro MUI_PAGE_DIRECTORY
Page custom ExtrasPage ExtrasPageLeave
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Var HWCODE
Var PawnCheck
Var WantPawnIO

; Optional extra: the PawnIO driver (CPU temperature / CPU power).
; The program itself checks this PC and tells Setup what is needed.
Function ExtrasPage
  InitPluginsDir
  File "/oname=$PLUGINSDIR\hwcheck.exe" "${EXE}"
  ExecWait '"$PLUGINSDIR\hwcheck.exe" --hwcheck' $HWCODE
  ${If} $HWCODE == ""
  ${OrIf} $HWCODE < 0
  ${OrIf} $HWCODE > 7
    StrCpy $HWCODE 0      ; check failed: offer nothing
  ${EndIf}
  StrCpy $WantPawnIO 0

  !insertmacro MUI_HEADER_TEXT "Optional extras" "CPU temperature and CPU power"
  nsDialogs::Create 1018
  Pop $0

  IntOp $1 $HWCODE & 4
  IntOp $2 $HWCODE & 2
  IntOp $3 $HWCODE & 1
  ReadRegDWORD $5 HKLM "${UNINSTKEY}" "PawnIOInstalledBySetup"
  ${If} $1 != 0
  ${AndIf} $5 == 1
    ${NSD_CreateLabel} 0 0 100% 100% "Nothing extra is needed on this PC.$\r$\n$\r$\nThe PawnIO driver was installed by an earlier version of LT MangoHud Windows and is kept. It is removed when you uninstall LT MangoHud Windows."
    Pop $0
  ${ElseIf} $1 != 0
    ${NSD_CreateLabel} 0 0 100% 100% "Nothing extra is needed on this PC.$\r$\n$\r$\nThe PawnIO driver is already installed here (another program uses it). LT MangoHud Windows will use it to show the CPU temperature and CPU power.$\r$\n$\r$\nIt stays installed when you uninstall LT MangoHud Windows, because the other program needs it."
    Pop $0
  ${ElseIf} $2 == 0
    ${NSD_CreateLabel} 0 0 100% 100% "Nothing extra is needed on this PC.$\r$\n$\r$\nThe optional PawnIO driver does not support this CPU, so it is not offered. All other values (FPS, GPU, RAM, battery) work without it. The CPU temperature will not be shown."
    Pop $0
  ${Else}
    ${If} $3 != 0
      StrCpy $4 "This PC already reports the CPU power without it, so the driver would only add the CPU temperature."
    ${Else}
      StrCpy $4 "This PC does not report the CPU power without it, so the driver adds the CPU temperature and the CPU power."
    ${EndIf}
    ${NSD_CreateLabel} 0 0 100% 50u "You do not need this for FPS, GPU, RAM and battery values. They work without any extra driver.$\r$\n$\r$\n$4"
    Pop $0
    ${NSD_CreateCheckbox} 0 56u 100% 12u "Download and install the PawnIO driver (adds CPU temperature)"
    Pop $PawnCheck
    ${NSD_CreateLabel} 0 74u 100% 50u "PawnIO is a signed open-source driver that tools like LibreHardwareMonitor and FanControl use for CPU sensors. Setup downloads its official setup from GitHub (internet needed). Some strict anti-cheat systems may react to kernel drivers. It is removed again when you uninstall LT MangoHud Windows."
    Pop $0
  ${EndIf}
  nsDialogs::Show
FunctionEnd

Function ExtrasPageLeave
  ${If} $PawnCheck != ""
    ${NSD_GetState} $PawnCheck $0
    ${If} $0 == ${BST_CHECKED}
      StrCpy $WantPawnIO 1
    ${EndIf}
  ${EndIf}
FunctionEnd

Function StartApp
  nsExec::Exec '"$SYSDIR\schtasks.exe" /Run /TN "${APPNAME} (Open)"'
  Pop $0
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${APPNAME} requires 64-bit Windows 10 or 11."
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section "Install"
  SetShellVarContext current

  ; --- remove the earlier injection-based version ("MangoHud Overlay"), if present ---
  ReadRegStr $1 HKLM "${OLDKEY}" "InstallLocation"
  ${If} $1 != ""
  ${AndIf} ${FileExists} "$1\Uninstall.exe"
    DetailPrint "Removing the previous version (MangoHud Overlay)..."
    ExecWait '"$1\Uninstall.exe" /S _?=$1'
    Delete "$1\Uninstall.exe"
    RMDir "$1"
  ${EndIf}

  ; --- stop a running copy (1.10+: through the starter; uiAccess programs cannot be started directly) ---
  ${If} ${FileExists} "$INSTDIR\${STARTEXE}"
    ExecWait '"$INSTDIR\${STARTEXE}" --quit'
  ${ElseIf} ${FileExists} "$INSTDIR\${EXE}"
    ExecWait '"$INSTDIR\${EXE}" --quit'
  ${EndIf}
  nsExec::Exec 'taskkill /F /IM "${EXE}" /IM "${STARTEXE}"'
  Pop $0

  SetOutPath "$INSTDIR"
  File "${EXE}"
  File "${STARTEXE}"
  ; --- UIAccess: trust this build's certificate (its private key no longer exists), replacing an earlier one ---
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "LT-MangoHud-signing.cer"
  nsExec::ExecToLog `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem Cert:\LocalMachine\Root,Cert:\LocalMachine\TrustedPublisher | Where-Object { $$_.Subject -eq '${CERTNAME}' } | Remove-Item; Import-Certificate -FilePath '$PLUGINSDIR\LT-MangoHud-signing.cer' -CertStoreLocation Cert:\LocalMachine\Root | Out-Null; Import-Certificate -FilePath '$PLUGINSDIR\LT-MangoHud-signing.cer' -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null"`
  Pop $0
  SetOutPath "$INSTDIR"
  File "app.ico"
  File "LICENSE-MangoHud.txt"
  File "THIRD_PARTY_NOTICES.txt"
  SetOutPath "$INSTDIR\pawnio"
  File "pawnio\IntelMSR.bin"
  File "pawnio\AMDFamily17.bin"
  File "pawnio\COPYING-PawnIO-Modules.txt"
  SetOutPath "$INSTDIR"
  ${If} $WantPawnIO == 1
    ; The PawnIO setup is not bundled: download the official, signed release.
    DetailPrint "Downloading the PawnIO setup from github.com/namazso/PawnIO.Setup..."
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File "pawnio-download.ps1"
    SetOutPath "$INSTDIR"
    nsExec::ExecToLog 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PLUGINSDIR\pawnio-download.ps1" "$INSTDIR\pawnio\PawnIO_setup.exe"'
    Pop $0
    ${If} $0 != 0
      DetailPrint "PawnIO could not be downloaded (code $0)."
      MessageBox MB_ICONEXCLAMATION "The PawnIO driver could not be downloaded (code $0). Check the internet connection and run Setup again to add it. Everything else works; the CPU temperature will not be shown."
    ${Else}
      DetailPrint "Installing the PawnIO driver..."
      ExecWait '"$INSTDIR\pawnio\PawnIO_setup.exe" -install -silent' $0
      ReadRegStr $1 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\PawnIO" "DisplayName"
      ${If} $1 != ""
        WriteRegDWORD HKLM "${UNINSTKEY}" "PawnIOInstalledBySetup" 1
        DetailPrint "PawnIO installed."
      ${Else}
        DetailPrint "PawnIO could not be installed (code $0)."
        MessageBox MB_ICONEXCLAMATION "The PawnIO driver could not be installed (code $0). Everything else works; the CPU temperature will not be shown."
      ${EndIf}
    ${EndIf}
  ${EndIf}

  ; --- scheduled tasks: start elevated without a UAC prompt (autostart + Start menu) ---
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APPNAME}"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "tasks.ps1"
  nsExec::ExecToLog 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PLUGINSDIR\tasks.ps1" create "$INSTDIR\${STARTEXE}"'
  Pop $0
  ${If} $0 != 0
    MessageBox MB_ICONEXCLAMATION "The scheduled task for ${APPNAME} could not be created (code $0).$\r$\nYou can still start the program from its folder."
  ${EndIf}
  SetOutPath "$INSTDIR"
  ; Autostart on by default (the app keeps this setting in sync with the task)
  WriteRegDWORD HKCU "Software\${APPNAME}" "Autostart" 1

  ; --- shortcut + uninstall entry ---
  CreateShortcut "$SMPROGRAMS\${APPNAME}.lnk" "$SYSDIR\schtasks.exe" '/Run /TN "${APPNAME} (Open)"' "$INSTDIR\app.ico" 0 SW_SHOWMINIMIZED
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "${UNINSTKEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKLM "${UNINSTKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTKEY}" "Publisher" "${APPNAME}"
  WriteRegStr HKLM "${UNINSTKEY}" "DisplayIcon" "$INSTDIR\app.ico"
  WriteRegStr HKLM "${UNINSTKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${UNINSTKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoRepair" 1
  WriteRegDWORD HKLM "${UNINSTKEY}" "EstimatedSize" 6000
SectionEnd

Section "Uninstall"
  SetShellVarContext current
  IfFileExists "$INSTDIR\${STARTEXE}" 0 +2
    ExecWait '"$INSTDIR\${STARTEXE}" --quit'
  nsExec::Exec 'taskkill /F /IM "${EXE}" /IM "${STARTEXE}"'
  Pop $0

  ; The signing certificate this setup trusted
  nsExec::ExecToLog `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem Cert:\LocalMachine\Root,Cert:\LocalMachine\TrustedPublisher | Where-Object { $$_.Subject -eq '${CERTNAME}' } | Remove-Item"`
  Pop $0

  ; PawnIO driver: remove only if this Setup installed it
  ReadRegDWORD $1 HKLM "${UNINSTKEY}" "PawnIOInstalledBySetup"
  ${If} $1 == 1
  ${AndIf} ${FileExists} "$INSTDIR\pawnio\PawnIO_setup.exe"
    DetailPrint "Removing the PawnIO driver..."
    ExecWait '"$INSTDIR\pawnio\PawnIO_setup.exe" -uninstall -silent' $0
  ${EndIf}

  ; Scheduled tasks
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "tasks.ps1"
  nsExec::ExecToLog 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PLUGINSDIR\tasks.ps1" remove'
  Pop $0
  SetOutPath "$TEMP"

  ; Undo the group membership only if an earlier version (1.1) added it.
  ReadRegStr $1 HKLM "${UNINSTKEY}" "PerfLogUser"
  ${If} $1 != ""
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File "perfgroup.ps1"
    nsExec::ExecToStack 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PLUGINSDIR\perfgroup.ps1" remove "$1"'
    Pop $0
    Pop $2
    SetOutPath "$TEMP"
  ${EndIf}

  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "${APPNAME}"
  DeleteRegKey HKCU "Software\${APPNAME}"
  DeleteRegKey HKLM "${UNINSTKEY}"

  Delete "$SMPROGRAMS\${APPNAME}.lnk"
  RMDir /r "$APPDATA\MangoHud"
  RMDir /r /REBOOTOK "$INSTDIR"
SectionEnd
