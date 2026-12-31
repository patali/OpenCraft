; The installer of OpenCraft for Windows. NSIS 3 compiles this file.
;
; Usage: makensis /DVERSION=<version> /DSTAGE=<directory> /DOUTFILE=<file> opencraft.nsi
;   (on macOS and Linux the options start with `-`: makensis -DVERSION=...)
;
;   VERSION  the version of OpenCraft, such as 0.8.0
;   STAGE    the directory that scripts/package-windows.ps1 makes: opencraft.exe, OpenCraft.ico,
;            LICENSE.txt, THIRD-PARTY-NOTICES.txt, and the directory `assets`
;   OUTFILE  the installer file to write
;
; The installation is for one user and needs no administrator rights:
;   %LOCALAPPDATA%\Programs\OpenCraft
; The profiles of the user are in %APPDATA%\OpenCraft. The uninstaller does not remove them.

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!ifndef VERSION
  !error "Give the version: /DVERSION=0.8.0"
!endif
!ifndef STAGE
  !error "Give the directory with the files: /DSTAGE=<directory>"
!endif
!ifndef OUTFILE
  !define OUTFILE "OpenCraft-${VERSION}-windows-x64-setup.exe"
!endif

!define NAME "OpenCraft"
!define EXECUTABLE "opencraft.exe"
!define UNINSTALLER "uninstall.exe"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenCraft"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define APP_KEY "Software\OpenCraft"

!include "MUI2.nsh"
!include "FileFunc.nsh"

Name "${NAME} ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\${NAME}"
InstallDirRegKey HKCU "${APP_KEY}" "InstallDir"
BrandingText "${NAME} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${NAME}"
VIAddVersionKey "FileDescription" "${NAME} installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "See LICENSE.txt"

!define MUI_ICON "${STAGE}\OpenCraft.ico"
!define MUI_UNICON "${STAGE}\OpenCraft.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXECUTABLE}"
!define MUI_FINISHPAGE_RUN_TEXT "Start ${NAME}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${STAGE}\LICENSE.txt"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; Ask a running OpenCraft to stop: its program file cannot change while it runs. The window
; of the notification area has the class OpenCraftNotificationArea.
!macro StopOpenCraft
  nsExec::Exec 'taskkill /IM ${EXECUTABLE}'
  Pop $0
  Sleep 1500
  nsExec::Exec 'taskkill /F /IM ${EXECUTABLE}'
  Pop $0
  Sleep 500
!macroend

Section "Install"
  SetShellVarContext current
  !insertmacro StopOpenCraft

  SetOutPath "$INSTDIR"
  File "${STAGE}\${EXECUTABLE}"
  File "${STAGE}\OpenCraft.ico"
  File "${STAGE}\LICENSE.txt"
  File "${STAGE}\THIRD-PARTY-NOTICES.txt"

  ; The assets of an earlier version go: a file that the new version does not have must not stay.
  RMDir /r "$INSTDIR\assets"
  SetOutPath "$INSTDIR\assets"
  File /r "${STAGE}\assets\*.*"
  SetOutPath "$INSTDIR"

  WriteUninstaller "$INSTDIR\${UNINSTALLER}"

  CreateShortcut "$SMPROGRAMS\${NAME}.lnk" "$INSTDIR\${EXECUTABLE}" "" "$INSTDIR\${EXECUTABLE}" 0

  WriteRegStr HKCU "${APP_KEY}" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${NAME}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\${EXECUTABLE}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\${UNINSTALLER}"'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\${UNINSTALLER}" /S'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  SetShellVarContext current
  !insertmacro StopOpenCraft

  Delete "$SMPROGRAMS\${NAME}.lnk"
  Delete "$INSTDIR\${EXECUTABLE}"
  Delete "$INSTDIR\OpenCraft.ico"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\THIRD-PARTY-NOTICES.txt"
  Delete "$INSTDIR\${UNINSTALLER}"
  RMDir /r "$INSTDIR\assets"
  ; Only if it is empty: the user can have files of their own there.
  RMDir "$INSTDIR"

  ; The start at login that the setting of OpenCraft writes.
  DeleteRegValue HKCU "${RUN_KEY}" "${NAME}"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  DeleteRegKey HKCU "${APP_KEY}"
SectionEnd
