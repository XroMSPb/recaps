#pragma once

// Task Scheduler Admin Autostart
BOOL IsAdminAutostartEnabled();
BOOL SetAdminAutostart(BOOL enable);

// Blacklist GUI dialog
void ShowIgnoredAppsDialog(HWND hParent);
