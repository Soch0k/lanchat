; LanChat modern desktop — per-user Windows 10/11 x64 installer.
;
; Build prerequisites (see packaging/windows/README.md):
;   * NSIS 3.x (makensis)
;   * dist\ produced by windeployqt with Qt 6.8+ MSVC2022 x64
;
; Compile from the desktop/ directory or pass an absolute payload path:
;   makensis /DVERSION=0.3.0 /DPAYLOAD_DIR=dist packaging/windows/lanchat.nsi
;
; The installer is per-user ($LOCALAPPDATA), never requests elevation, and
; keeps QSettings + the message cache when uninstalling unless the user
; explicitly asks to delete them.
;
; Code signing is a separate post-build step (signtool, SHA-256 + timestamp).
; Never put a certificate or password in this script.

Unicode true
ManifestDPIAware true

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"
!include "x64.nsh"
!include "Sections.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "0.4.2"
!endif
!ifndef VERSION_QUAD
  !define VERSION_QUAD "0.4.2.0"
!endif
!ifndef PAYLOAD_DIR
  !define PAYLOAD_DIR "..\..\dist"
!endif
!ifndef OUTFILE
  !define OUTFILE "LanChat-Setup-Windows10-11-x64.exe"
!endif

!define APP_NAME "LanChat"
!define APP_EXE "lanchat.exe"
!define APP_PUBLISHER "LanChat"
!define INSTALL_DIR "$LOCALAPPDATA\LanChat\App"
!define DATA_DIR "$LOCALAPPDATA\LanChat\LanChatModern"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\LanChatModern"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define RUN_VALUE "LanChatModern"

; Section indexes for .onInit / -Post. Do not reorder without updating them.
; The SEC_* identifiers themselves are declared by the Section commands below;
; these IDX_* aliases are safe to reference before those declarations.
!define IDX_MAIN 0
!define IDX_DESKTOP 1
!define IDX_AUTOSTART 2

Name "${APP_NAME}"
OutFile "${OUTFILE}"
InstallDir "${INSTALL_DIR}"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "LanChat modern desktop (Windows 10/11 x64)"
ShowInstDetails nevershow
ShowUninstDetails nevershow

VIProductVersion "${VERSION_QUAD}"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "LanChat modern desktop installer"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "LegalCopyright" "LanChat"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Установка LanChat"
!define MUI_WELCOMEPAGE_TEXT "LanChat — корпоративный мессенджер для локальной сети.$\r$\n$\r$\nУстановка только для текущего пользователя, без прав администратора.$\r$\n$\r$\nWindows 10/11 x64. Для Windows 7 используйте отдельный установщик LanChat-Setup-Windows7-x64.exe."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "Запустить LanChat"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Russian"

Function .onInit
  SetShellVarContext current

  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP|MB_OK "Этот установщик предназначен только для Windows 10/11 x64.$\r$\n$\r$\nДля Windows 7 используйте LanChat-Setup-Windows7-x64.exe."
    Abort
  ${EndIf}

  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP|MB_OK "Нужна 64-разрядная Windows 10/11. 32-разрядная ОС не поддерживается современным клиентом."
    Abort
  ${EndIf}

  SetRegView 64

  ; Preserve an existing autostart choice across upgrades.
  ReadRegStr $0 HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${If} $0 != ""
    SectionSetFlags ${IDX_AUTOSTART} ${SF_SELECTED}
  ${EndIf}

  ; Preserve an existing desktop shortcut choice.
  IfFileExists "$DESKTOP\LanChat.lnk" 0 +2
    SectionSetFlags ${IDX_DESKTOP} ${SF_SELECTED}

!ifdef HAVE_NSPROCESS
  nsProcess::_FindProcess "${APP_EXE}"
  Pop $0
  ${If} $0 == 0
    MessageBox MB_YESNO|MB_ICONQUESTION "LanChat запущен. Закрыть его для установки?" IDNO stop_install
    nsProcess::_KillProcess "${APP_EXE}"
    Sleep 1000
  ${EndIf}
!endif
  Goto done
stop_install:
  Abort
done:
FunctionEnd

Section "LanChat (обязательно)" SEC_MAIN
  SectionIn RO
  CreateDirectory "$INSTDIR"
  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD_DIR}\*"

  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateDirectory "$SMPROGRAMS\LanChat"
  CreateShortcut "$SMPROGRAMS\LanChat\LanChat.lnk" "$INSTDIR\${APP_EXE}"
  CreateShortcut "$SMPROGRAMS\LanChat\Удалить LanChat.lnk" "$INSTDIR\Uninstall.exe"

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
  CreateShortcut "$DESKTOP\LanChat.lnk" "$INSTDIR\${APP_EXE}"
SectionEnd

Section /o "Запускать при входе (в трее)" SEC_AUTOSTART
  WriteRegStr HKCU "${RUN_KEY}" "${RUN_VALUE}" "$\"$INSTDIR\${APP_EXE}$\" --minimized"
SectionEnd

; Always runs after the visible sections. Removes a stale Run value if the
; user unchecked autostart, and warns about a missing app-local VC runtime.
Section "-Post"
  SectionGetFlags ${IDX_AUTOSTART} $0
  IntOp $0 $0 & ${SF_SELECTED}
  ${If} $0 == 0
    DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${EndIf}

  IfFileExists "$INSTDIR\vcruntime140.dll" vc_ok
  IfFileExists "$SYSDIR\vcruntime140.dll" vc_ok
  IfFileExists "$SYSDIR\msvcp140.dll" vc_ok
  MessageBox MB_ICONEXCLAMATION|MB_OK "Не найден Visual C++ 2015-2022 x64 runtime.$\r$\n$\r$\nПересоберите dist с 'windeployqt --compiler-runtime' (рекомендуется) или установите Microsoft Visual C++ 2015-2022 Redistributable (x64). Без этого приложение может не запуститься."
vc_ok:
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_MAIN} "Основные файлы LanChat, Qt 6, Qt TLS, ярлыки и uninstaller."
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_DESKTOP} "Создать ярлык LanChat на рабочем столе."
  !insertmacro MUI_DESCRIPTION_TEXT ${IDX_AUTOSTART} "Запускать LanChat в трее при входе в Windows. Можно отключить позже в приложении."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function un.onInit
  SetShellVarContext current
  SetRegView 64
FunctionEnd

Section "Uninstall"
  SetShellVarContext current
  SetRegView 64

!ifdef HAVE_NSPROCESS
  nsProcess::_FindProcess "${APP_EXE}"
  Pop $0
  ${If} $0 == 0
    MessageBox MB_YESNO|MB_ICONQUESTION "LanChat запущен. Закрыть его для удаления?" IDNO stop_uninstall
    nsProcess::_KillProcess "${APP_EXE}"
    Sleep 1000
  ${EndIf}
!endif

  Delete "$DESKTOP\LanChat.lnk"
  RMDir /r "$SMPROGRAMS\LanChat"
  DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  DeleteRegKey HKCU "${UNINST_KEY}"

  ; Settings live under HKCU\Software\LanChat\LanChatModern; the message cache
  ; and refresh token live under %LOCALAPPDATA%\LanChat\LanChatModern.
  ; Preserve them by default; delete only on explicit confirmation.
  IfSilent keep_settings
  MessageBox MB_YESNO|MB_ICONQUESTION "Удалить настройки, кэш сообщений и сохранённую сессию LanChat?$\r$\n$\r$\nВыберите «Нет», чтобы сохранить адрес сервера и кэш для повторной установки." IDNO keep_settings
    RMDir /r "${DATA_DIR}"
    DeleteRegKey HKCU "Software\LanChat\LanChatModern"
    RMDir "$LOCALAPPDATA\LanChat"
  keep_settings:

  RMDir /r "$INSTDIR"
  Goto done
stop_uninstall:
  Abort
done:
SectionEnd
