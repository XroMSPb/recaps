Recaps
------------------------------------

This simple program allows you to switch between languages using the mostly-unused CapsLock key.

Just press CapsLock and the language will change. You can use Alt-CapsLock if you still need the old CapsLock action - to write a lot of text in capital letters.

If you accidentally typed some text in the wrong layout, Ctrl-CapsLock should fix it (including smart number-row symbol and punctuation conversion). If text is already selected, pressing CapsLock will switch the language and convert the selection automatically.

Pressing Shift-CapsLock cycles the case of the selected text or current field (lower -> UPPER -> Title Case) and fixes accidental inverted CapsLock typing.

Right-click the tray icon and open **Settings** to enable, disable or reassign the shortcuts, choose and reorder the layouts in the cycle, and manage ignored applications, sound and the caret indicator. **Restore default shortcuts** resets the three action shortcuts and the two Alt+Shift assignments.

Use **Interface language** in Settings to choose English, Russian, or the Windows display language. In Russian the setting is called **Язык интерфейса**.

The tray icon shows the language the active window is using, so you can tell at a glance what typing will produce. When switching layouts, a subtle floating badge briefly appears near your text caret or cursor showing the active language.

The menu on that icon also lets you:
- Toggle the floating caret indicator and subtle sound feedback on switch.
- Pause Recaps when CapsLock has to be CapsLock for a while.
- Start Recaps with Windows normally or as Administrator (via Task Scheduler, allowing it to work inside elevated tools like Windows Terminal, Task Manager, etc. without UAC prompts).
- Open Settings or quickly ignore the current active application.
- Open Diagnostics to see the last shortcut, layout request and text operation. The dialog shows statuses without recording typed text.

By default LeftAlt-LeftShift selects the first enabled layout in the cycle and
RightAlt-RightShift selects the second. Settings can assign a specific layout
to either combination or disable that assignment in Recaps. Windows may
handle Alt+Shift separately if its own shortcut is enabled.

Turn off **Convert selected text when switching** if CapsLock should only
change the layout. With **Correct the last word** enabled, the Correct layout
action still uses a selection when present and otherwise corrects one word
before the caret.

Where it does not work
------------------------------------

Recaps cannot switch the layout in the Windows Security credential prompt - the window that asks for a user
name and password when you connect to a network share. That window is protected against programmatic input,
and the protection is thorough: it ignores the layout change message, it ignores an injected Win+Space that
works in every other window, and the keys pressed in it never reach a low level keyboard hook at all, so
Recaps is never even told about them. This is not something a program can work around, and it is the same for
every tool of this kind. Switch the layout there by hand with Win+Space, or pick the layout you need before
the prompt appears: it takes the system layout when it opens.

The UAC prompt and the sign-in screen are out of reach for the same reason, only more so - they live on a
separate desktop, where no program of yours is running at all.

Enjoy!

Eli Golovinsky
http://www.gooli.org/


Regression checks
------------------------------------

Run `powershell -File tests/run.ps1 -Platform x64` or change the platform to
`Win32`. The checks use simulated keyboard and clipboard events, so they can
run without editing the desktop clipboard or sending keys to open applications.

Revision history
------------------------------------
0.14	Added a Russian interface and installer, and a language selector in Settings.

0.13	Kept newer clipboard copies during text correction, added diagnostics
	and automated checks for shortcuts, focus changes and clipboard updates.

0.12	Fixed last-word correction for words containing punctuation keys,
	such as Lj,hsq typed instead of Добрый.

0.11	Added unified settings, configurable shortcuts and layout order,
	explicit left/right Alt+Shift assignments, and last-word correction.

0.10	Fixed repeated CapsLock actions, modifier handling in shortcuts,
	and case conversion for Cyrillic text.

0.9	Brought up to date for Windows 10 and 11.
	The tray icon now shows the current language.
	The layout is also switched through the Text Services
	Framework, so it changes in Store and WinUI applications
	as well, and the selected text is found through UI
	Automation rather than guessed at.
	Fixed the keyboard hook being dropped by Windows, the
	tray icon disappearing when Explorer restarts, and
	several ways the clipboard could be left holding the
	wrong thing.
	Builds for 64-bit Windows, remembers its settings per
	keyboard layout instead of per language name, and keeps
	its own temporary data out of the clipboard history.
	The menu can pause Recaps, start it with Windows and
	keep it out of applications you name.

0.8 Added conversion of currently selected text.

0.7 Added LeftAlt-LeftShift and RightAlt-RightShift combinations.

0.6	Added conversion of text typed with the wrong layout 
	using Ctrl-CapsLock. Alt-CapsLock now changes the old 
	CapsLock mode.

0.5	Fixed selected languages configuration not being saved 
	in the registry.

0.4	Fixed language not being switched in some applications.

0.3	Added a tray icon, a menu and support for more than two 
	languages. Recaps now cycles between the languages selected
	in the menu.

0.2	Changed Shift-CapsLock to change language as well as CapsLock.
	Ctrl-CapsLock now changes the old CapsLock mode.

0.1	Initial release
