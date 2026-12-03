# Recaps release workflow

After each significant, completed change to Recaps, increment the version in
`version.h`, `recaps.manifest`, `build.bat`, and `setup.iss`. Build the Win32
and x64 Release binaries, then compile `setup.iss` with Inno Setup 6.
Verify that the installer under `Output/` reports the new version and link it
when handing off the change.
