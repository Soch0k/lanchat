; LanChat legacy client — per-user Windows 7 SP1 installer.
;
; This is a SEPARATE product from LanChat-Setup-Windows10-11-x64.exe:
;   * binary: LanChatWin7.exe (Qt 5.15.x, MSVC 2019, x64 by default)
;   * Qt 5, OpenSSL 1.1.1-compatible app-local DLLs, app-local CRT
;   * feature-frozen: protocol compatibility and critical security fixes only
;
; Build prerequisites and the full payload checklist are in
; packaging/README.md and packaging/windows/README.md.
;
; Compile:
;   makensis /DVERSION=0.4.0 /DARCH=x64 /DPAYLOAD_DIR=dist-win7 packaging/windows/lanchat-win7.nsi
;   makensis /DVERSION=0.4.0 /DARCH=x86 /DOUTFILE=LanChat-Setup-Windows7-x86.exe ...
;
; Never put a code-signing certificate or password in this script.

Unicode true
ManifestDPIAware true

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"
!include "x64.nsh"
!include "Sections.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "0.5.0"
!endif
!ifndef VERSION_QUAD
  !define VERSION_QUAD "0.5.0.0"
!endif
!ifndef ARCH
  !define ARCH "x64"
!endif
!ifndef PAYLOAD_DIR
  !define PAYLOAD_DIR "..\..\dist-win7"
!endif
!ifndef OUTFILE
  !define OUTFILE "LanChat-Setup-Windows7-x64.exe"
!endif

!define APP_NAME "LanChat для Windows 7"
!define APP_SHORT "LanChatWin7"
!define APP_EXE "LanChatWin7.exe"
!define APP_PUBLISHER "LanChat"
!define INSTALL_DIR "$LOCALAPPDATA\LanChatWin7"
!define SETTINGS_KEY "Software\LanChat\LanChat Win7"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\LanChatWin7"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define RUN_VALUE "LanChatWin7"
!define IDX_MAIN 0
!define IDX_DESKTOP 1
!define IDX_AUTOSTART 2

Name "${APP_NAME}"
OutFile "${OUTFILE}"
InstallDir "${INSTALL_DIR}"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "LanChat legacy (Windows 7 SP1, ${ARCH})"
ShowInstDetails nevershow
ShowUninstDetails nevershow

VIProductVersion "${VERSION_QUAD}"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "LanChat installer for Windows 7 SP1"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "LegalCopyright" "LanChat"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Установка LanChat для Windows 7"
!define MUI_WELCOMEPAGE_TEXT "Отдельный legacy-клиент для Windows 7 SP1 x64.$\r$\n$\r$\nФункции заморожены: только совместимость с протоколом и критические исправления безопасности. Это не основной клиент; для Windows 10/11 используйте LanChat-Setup-Windows10-11-x64.exe.$\r$\n$\r$\nУстановка только для текущего пользователя, без прав администратора."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "Запустить LanChat"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Russian"

; Checks whether a servicing-stack package prefix "Package_for_<KB>" exists.
; Input:  $R0 = KB number, e.g. KB2999226
; Output: $R1 = 1 if found, 0 otherwise
Function CheckKBPackage
  StrCpy $R1 0
  StrCpy $R2 0
  StrCpy $R3 "Package_for_$R0"
  StrLen $R4 $R3
  kb_loop:
    EnumRegKey $R5 HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\Component Based Servicing\Packages" $R2
    StrCmp $R5 "" kb_done
    StrCpy $R6 $R5 $R4
    StrCmp $R6 $R3 kb_found
    IntOp $R2 $R2 + 1
    IntCmp $R2 5000 kb_done kb_loop kb_done
  kb_found:
    StrCpy $R1 1
  kb_done:
FunctionEnd

Function .onInit
  SetShellVarContext current

  ${If} ${AtLeastWin8}
    MessageBox MB_ICONSTOP|MB_OK "Этот установщик предназначен только для Windows 7 SP1.$\r$\n$\r$\nДля Windows 8/10/11 используйте LanChat-Setup-Windows10-11-x64.exe."
    Abort
  ${EndIf}

  ${If} ${RunningX64}
    SetRegView 64
  ${Else}
    SetRegView 32
  ${EndIf}

  ; Require the exact architecture of this artifact. Do not silently install
  ; an x86 package on x64 (or vice versa).
  ${If} ${RunningX64}
    StrCmp "${ARCH}" "x64" arch_ok
    MessageBox MB_ICONSTOP|MB_OK "Это x86-установщик. На 64-разрядной Windows 7 используйте LanChat-Setup-Windows7-x64.exe (x64)."
    Abort
  ${Else}
    StrCmp "${ARCH}" "x86" arch_ok
    MessageBox MB_ICONSTOP|MB_OK "Это x64-установщик. На 32-разрядной Windows 7 используйте LanChat-Setup-Windows7-x86.exe."
    Abort
  ${EndIf}
arch_ok:

  ReadRegStr $0 HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion" "CurrentBuildNumber"
  StrCmp $0 "7601" sp1_ok
    MessageBox MB_ICONSTOP|MB_OK "Нужна Windows 7 с пакетом обновления 1 (SP1, build 7601). Обновите ОС и повторите установку."
    Abort
sp1_ok:

  ; KB checks are advisory: a slipstreamed/offline image may not expose the
  ; package key. App-local UCRT and OpenSSL reduce the dependency, but SHA-2
  ; code signing still needs KB4474419 + KB4490628 on a clean Win7.
  StrCpy $R7 ""
  StrCpy $R0 "KB2999226"
  Call CheckKBPackage
  ${If} $R1 == 0
    StrCpy $R7 "$R7 KB2999226 (UCRT)"
  ${EndIf}
  StrCpy $R0 "KB4474419"
  Call CheckKBPackage
  ${If} $R1 == 0
    StrCpy $R7 "$R7 KB4474419 (SHA-2)"
  ${EndIf}
  StrCpy $R0 "KB4490628"
  Call CheckKBPackage
  ${If} $R1 == 0
    StrCpy $R7 "$R7 KB4490628 (servicing stack)"
  ${EndIf}
  StrCpy $R0 "KB3140245"
  Call CheckKBPackage
  ${If} $R1 == 0
    StrCpy $R7 "$R7 KB3140245 (TLS 1.2)"
  ${EndIf}

  IfFileExists "$SYSDIR\ucrtbase.dll" ucrt_present
    StrCpy $R7 "$R7 UCRT (файл ucrtbase.dll не найден; используйте app-local UCRT)"
ucrt_present:

  ${If} $R7 != ""
    MessageBox MB_YESNO|MB_ICONEXCLAMATION "Не найдены или не подтверждены компоненты:$R7$\r$\n$\r$\nБез них возможны проблемы с запуском, SHA-2-подписью или TLS. Продолжить установку?" IDYES kb_ok
    Abort
  ${EndIf}
kb_ok:

  ReadRegStr $0 HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${If} $0 != ""
    SectionSetFlags ${IDX_AUTOSTART} ${SF_SELECTED}
  ${EndIf}
  IfFileExists "$DESKTOP\LanChat Win7.lnk" 0 +2
    SectionSetFlags ${IDX_DESKTOP} ${SF_SELECTED}

!ifdef HAVE_NSPROCESS
  nsProcess::_FindProcess "${APP_EXE}"
  Pop $0
  ${If} $0 == 0
    MessageBox MB_YESNO|MB_ICONQUESTION "LanChat для Windows 7 запущен. Закрыть его для установки?" IDNO stop_install
    nsProcess::_KillProcess "${APP_EXE}"
    Sleep 1000
  ${EndIf}
!endif
  Goto done
stop_install:
  Abort
done:
FunctionEnd

Section "LanChat для Windows 7 (обязательно)" SEC_MAIN
  SectionIn RO
  CreateDirectory "$INSTDIR"
  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD_DIR}\*"

  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateDirectory "$SMPROGRAMS\LanChat Win7"
  CreateShortcut "$SMPROGRAMS\LanChat Win7\LanChat.lnk" "$INSTDIR\${APP_EXE}"
  CreateShortcut "$SMPROGRAMS\LanChat Win7\Удалить LanChat.lnk" "$INSTDIR\Uninstall.exe"

  WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINST_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE},0"
  WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" "$\"$INSTDIR\Uninstall.exe$\""
  WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" "$\"$INSTDIR\Uninstall.exe$\" /S"
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1

  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" $0
SectionEnd

Section /o "Ярлык на рабочем столе" SEC_DESKTOP
  CreateShortcut "$DESKTOP\LanChat Win7.lnk" "$INSTDIR\${APP_EXE}"
SectionEnd

Section /o "Запускать при входе (в трее)" SEC_AUTOSTART
  WriteRegStr HKCU "${RUN_KEY}" "${RUN_VALUE}" "$\"$INSTDIR\${APP_EXE}$\" --minimized"
SectionEnd

Section "-Post"
  SectionGetFlags ${IDX_AUTOSTART} $0
  IntOp $0 $0 & ${SF_SELECTED}
  ${If} $0 == 0
    DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${EndIf}

  ; Payload sanity checks after extraction. App-local UCRT/VC++ are preferred
  ; for a fully per-user install; a missing system runtime is only a warning.
  IfFileExists "$INSTDIR\ucrtbase.dll" crt_ok
  IfFileExists "$SYSDIR\ucrtbase.dll" crt_ok
  MessageBox MB_ICONEXCLAMATION|MB_OK "В поставке нет app-local UCRT, и системный UCRT не найден. Установите KB2999226 либо пересоберите payload с app-local CRT. Приложение может не запуститься."
crt_ok:

  IfFileExists "$INSTDIR\vcruntime140.dll" vc_ok
  IfFileExists "$SYSDIR\vcruntime140.dll" vc_ok
  MessageBox MB_ICONEXCLAMATION|MB_OK "Не найден Visual C++ 2019 x64 runtime (vcruntime140.dll). Добавьте app-local CRT в payload или установите VC++ 2015-2019 Redistributable."
vc_ok:

  IfFileExists "$INSTDIR\libssl*.dll" ssl_ok
  IfFileExists "$INSTDIR\libcrypto*.dll" ssl_ok
  MessageBox MB_ICONEXCLAMATION|MB_OK "В каталоге установки не найдены libssl/libcrypto. Qt 5.15 не сможет установить TLS-соединение. Проверьте payload и совместимость OpenSSL с Qt."
ssl_ok:
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_MAIN} "Legacy-клиент, Qt 5.15, OpenSSL, app-local CRT, ярлыки и uninstaller."
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_DESKTOP} "Создать ярлык LanChat на рабочем столе."
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_AUTOSTART} "Запускать legacy-клиент в трее при входе в Windows."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function un.onInit
  SetShellVarContext current
  ${If} ${RunningX64}
    SetRegView 64
  ${Else}
    SetRegView 32
  ${EndIf}
FunctionEnd

Section "Uninstall"
  SetShellVarContext current
  ${If} ${RunningX64}
    SetRegView 64
  ${Else}
    SetRegView 32
  ${EndIf}

!ifdef HAVE_NSPROCESS
  nsProcess::_FindProcess "${APP_EXE}"
  Pop $0
  ${If} $0 == 0
    MessageBox MB_YESNO|MB_ICONQUESTION "LanChat для Windows 7 запущен. Закрыть его для удаления?" IDNO stop_uninstall
    nsProcess::_KillProcess "${APP_EXE}"
    Sleep 1000
  ${EndIf}
!endif

  Delete "$DESKTOP\LanChat Win7.lnk"
  RMDir /r "$SMPROGRAMS\LanChat Win7"
  DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  DeleteRegKey HKCU "${UNINST_KEY}"

  ; QSettings stores the server URL and last username. Preserve by default.
  IfSilent keep_settings
  MessageBox MB_YESNO|MB_ICONQUESTION "Удалить настройки LanChat (адрес сервера, имя пользователя)?$\r$\n$\r$\nВыберите «Нет», чтобы сохранить их для повторной установки." IDNO keep_settings
    DeleteRegKey HKCU "${SETTINGS_KEY}"
  keep_settings:

  RMDir /r "$INSTDIR"
  RMDir "$LOCALAPPDATA\LanChatWin7"
  Goto done
stop_uninstall:
  Abort
done:
SectionEnd
