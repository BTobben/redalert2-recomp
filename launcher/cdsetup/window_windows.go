package main

import (
	"fmt"
	"runtime"
	"strings"
	"syscall"
	"unsafe"
)

var (
	user32              = syscall.NewLazyDLL("user32.dll")
	kernel32            = syscall.NewLazyDLL("kernel32.dll")
	gdi32               = syscall.NewLazyDLL("gdi32.dll")
	createWindow        = user32.NewProc("CreateWindowExW")
	defWindowProc       = user32.NewProc("DefWindowProcW")
	sendMessage         = user32.NewProc("SendMessageW")
	setWindowText       = user32.NewProc("SetWindowTextW")
	getWindowStyle      = user32.NewProc("GetWindowLongW")
	getWindowText       = user32.NewProc("GetWindowTextW")
	getWindowTextLength = user32.NewProc("GetWindowTextLengthW")
	showWindow          = user32.NewProc("ShowWindow")
	enableWindow        = user32.NewProc("EnableWindow")
	moveWindow          = user32.NewProc("MoveWindow")
	focusWindow         = user32.NewProc("SetFocus")
	messageBox          = user32.NewProc("MessageBoxW")
	destroyWindow       = user32.NewProc("DestroyWindow")
	getClientRect       = user32.NewProc("GetClientRect")
	shellExecute        = syscall.NewLazyDLL("shell32.dll").NewProc("ShellExecuteW")
)

const (
	wsChild        = 0x40000000
	wsVisible      = 0x10000000
	wsTabStop      = 0x00010000
	wsGroup        = 0x00020000
	wsVScroll      = 0x00200000
	wsExClientEdge = 0x200
	wmSetFont      = 0x30
	bmGetCheck     = 0xf0
	bmSetCheck     = 0xf1
	cbAddString    = 0x143
	cbGetCurSel    = 0x147
	cbSetCurSel    = 0x14e
)

type winRect struct{ left, top, right, bottom int32 }
type winMsg struct {
	window         uintptr
	message        uint32
	wParam, lParam uintptr
	time           uint32
	x, y           int32
	private        uint32
}
type winClass struct {
	style                              uint32
	proc                               uintptr
	classExtra, windowExtra            int32
	instance, icon, cursor, background uintptr
	menu, class                        *uint16
}

func wide(text string) *uint16 {
	p, _ := syscall.UTF16PtrFromString(strings.ReplaceAll(text, "\x00", ""))
	return p
}

type winControl uintptr

func (c winControl) send(msg, a, b uintptr) uintptr {
	value, _, _ := sendMessage.Call(uintptr(c), msg, a, b)
	return value
}
func (c winControl) set(text string) {
	setWindowText.Call(uintptr(c), uintptr(unsafe.Pointer(wide(text))))
}
func (c winControl) addOption(option string) {
	sendMessage.Call(uintptr(c), cbAddString, 0, uintptr(unsafe.Pointer(wide(option))))
}
func (c winControl) text() string {
	length, _, _ := getWindowTextLength.Call(uintptr(c))
	buf := make([]uint16, length+1)
	getWindowText.Call(uintptr(c), uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)))
	return syscall.UTF16ToString(buf)
}
func (c winControl) visible(on bool) {
	cmd := uintptr(0)
	if on {
		cmd = 8 // SW_SHOWNA
	}
	// Re-showing an already-visible child can take focus during a click.
	style, _, _ := getWindowStyle.Call(uintptr(c), ^uintptr(15)) // GWL_STYLE
	if (style&wsVisible != 0) != on {
		showWindow.Call(uintptr(c), cmd)
	}
}
func (c winControl) enabled(on bool) {
	flag := uintptr(0)
	if on {
		flag = 1
	}
	enableWindow.Call(uintptr(c), flag)
}
func (c winControl) checked() bool { return c.send(bmGetCheck, 0, 0) != 0 }

func startExplorer(path string) error {
	value, _, _ := shellExecute.Call(0, uintptr(unsafe.Pointer(wide("open"))), uintptr(unsafe.Pointer(wide(path))), 0, 0, 1)
	if value <= 32 {
		return fmt.Errorf("Windows could not open %s", path)
	}
	return nil
}

// Windows dispatches every message for this top-level window on its owning thread.
func runWindowsWizard(a *installer) error {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	instance, _, _ := kernel32.NewProc("GetModuleHandleW").Call(0)
	stockFont, _, _ := gdi32.NewProc("GetStockObject").Call(17) // DEFAULT_GUI_FONT
	var dpi uintptr
	if proc := user32.NewProc("GetDpiForSystem"); proc.Find() == nil {
		dpi, _, _ = proc.Call()
	}
	if dpi == 0 {
		dpi = 96
	}
	font := createWizardFont(int(dpi), 9, 400, "Segoe UI")
	if font != 0 {
		defer gdi32.NewProc("DeleteObject").Call(font)
	} else {
		font = stockFont
	}
	heading := createWizardFont(int(dpi), 20, 750, "Segoe UI")
	if heading != 0 {
		defer gdi32.NewProc("DeleteObject").Call(heading)
	} else {
		heading = font
	}
	theme := newSetupTheme(int(dpi))
	if theme != nil {
		defer theme.close()
	}
	common := [2]uint32{8, 0x20} // ICC_PROGRESS_CLASS
	syscall.NewLazyDLL("comctl32.dll").NewProc("InitCommonControlsEx").Call(uintptr(unsafe.Pointer(&common)))
	language, _, _ := kernel32.NewProc("GetUserDefaultUILanguage").Call()
	view := &winWizard{installer: a, instance: instance, font: font, headingFont: heading, dpi: int(dpi), theme: theme,
		dutch: language&0x3ff == 0x13, controls: map[uintptr]winControl{}, complete: make(chan func(), 1),
		locationResults: make(chan locationResult, 1), placementOffered: make(map[string]bool)}
	cursor, _, _ := user32.NewProc("LoadCursorW").Call(0, 32512)
	icon, _, _ := user32.NewProc("LoadIconW").Call(instance, 101)
	class := winClass{
		proc: syscall.NewCallback(view.windowProc), instance: instance, icon: icon, cursor: cursor,
		background: 16, // COLOR_BTNFACE + 1
		class:      wide("RA2RecompSetupWizard"),
	}
	result, _, err := user32.NewProc("RegisterClassW").Call(uintptr(unsafe.Pointer(&class)))
	if result == 0 {
		return fmt.Errorf("RegisterClassW: %w", err)
	}
	const style = 0x00cf0000 | 0x02000000 // WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN
	width := 750
	if theme != nil {
		width = 968
	}
	size := winRect{right: int32(view.px(width)), bottom: int32(view.px(600))}
	if proc := user32.NewProc("AdjustWindowRectExForDpi"); proc.Find() == nil {
		proc.Call(uintptr(unsafe.Pointer(&size)), style, 0, 0, dpi)
	} else {
		user32.NewProc("AdjustWindowRectEx").Call(uintptr(unsafe.Pointer(&size)), style, 0, 0)
	}
	hwnd, _, err := createWindow.Call(0, uintptr(unsafe.Pointer(class.class)), uintptr(unsafe.Pointer(wide("Red Alert 2 Recomp Setup"))), style,
		0x80000000, 0x80000000, uintptr(size.right-size.left), uintptr(size.bottom-size.top), 0, 0, instance, 0)
	if hwnd == 0 {
		return fmt.Errorf("CreateWindowExW: %w", err)
	}
	view.window = hwnd
	if theme != nil {
		theme.styleWindow(hwnd)
	}
	if err := view.createControls(); err != nil {
		destroyWindow.Call(hwnd)
		return err
	}
	view.layout()
	view.refresh()
	timer, _, err := user32.NewProc("SetTimer").Call(hwnd, 1, 150, 0)
	if timer == 0 {
		destroyWindow.Call(hwnd)
		return fmt.Errorf("SetTimer: %w", err)
	}
	showWindow.Call(hwnd, 1)
	focusWindow.Call(uintptr(view.controls[homeInstall]))
	get := user32.NewProc("GetMessageW")
	dialog := user32.NewProc("IsDialogMessageW")
	translate := user32.NewProc("TranslateMessage")
	dispatch := user32.NewProc("DispatchMessageW")
	var msg winMsg
	for {
		r, _, err := get.Call(uintptr(unsafe.Pointer(&msg)), 0, 0, 0)
		if int32(r) == -1 {
			return fmt.Errorf("GetMessageW: %w", err)
		}
		if r == 0 {
			return nil
		}
		if handled, _, _ := dialog.Call(hwnd, uintptr(unsafe.Pointer(&msg))); handled == 0 {
			translate.Call(uintptr(unsafe.Pointer(&msg)))
			dispatch.Call(uintptr(unsafe.Pointer(&msg)))
		}
	}
}

func (v *winWizard) windowProc(hwnd, message, wParam, lParam uintptr) uintptr {
	switch message {
	case 0x14: // WM_ERASEBKGND
		if v.theme != nil {
			return 1
		}
	case 0x0F: // WM_PAINT
		if v.theme != nil {
			v.paintSetup(hwnd)
			return 0
		}
	case 0x2B: // WM_DRAWITEM
		if v.theme != nil && v.drawSetupControl((*winDrawItem)(unsafe.Pointer(lParam))) {
			return 1
		}
	case 0x133, 0x134: // WM_CTLCOLOREDIT, WM_CTLCOLORLISTBOX
		if theme := v.theme; theme != nil {
			return theme.colors(wParam, setupField, setupText, theme.fieldBrush)
		}
	case 0x135, 0x138: // WM_CTLCOLORBTN, WM_CTLCOLORSTATIC
		if theme := v.theme; theme != nil {
			id, _, _ := user32.NewProc("GetDlgCtrlID").Call(lParam)
			switch {
			case id == statusControl && v.page == 0:
				return theme.colors(wParam, setupBase, setupAmber, theme.baseBrush)
			case id == mediaAlliedPath || id == mediaSovietPath:
				return theme.colors(wParam, setupField, setupText, theme.fieldBrush)
			case id == logControl || id == alliedPath || id == sovietPath || id == patchPath || id == hdSource || id == location:
				return theme.colors(wParam, setupField, setupMuted, theme.fieldBrush)
			case id >= alliedLabel && id <= hdOpen && (v.page == homeInstall || v.page == homeUpdate):
				return theme.colors(wParam, setupCard, setupText, theme.cardBrush)
			case id == introControl || id == logLabel:
				return theme.colors(wParam, setupBase, setupMuted, theme.baseBrush)
			case id == statusControl:
				return theme.colors(wParam, setupBase, setupAmber, theme.baseBrush)
			}
			return theme.colors(wParam, setupBase, setupText, theme.baseBrush)
		}
	case 0x24: // WM_GETMINMAXINFO
		// MINMAXINFO is five POINTs. The fourth is the minimum tracking size.
		points := (*[10]int32)(unsafe.Pointer(lParam))
		points[6], points[7] = int32(v.px(690)), int32(v.px(635))
		return 0
	case 0x05: // WM_SIZE
		if v.window != 0 {
			v.layout()
		}
		return 0
	case 0x0111: // WM_COMMAND
		id, notification := wParam&0xffff, (wParam>>16)&0xffff
		if lParam == 0 {
			return 0
		}
		if id == location {
			switch notification {
			case 1, 9: // CBN_SELCHANGE, CBN_SELENDOK
				v.locationSelected = true
			case 5: // CBN_EDITCHANGE
				v.refresh()
			}
			return 0
		}
		if notification == 0 || id == languageControl && notification == 1 {
			v.command(id)
		}
		return 0
	case 0x0113: // WM_TIMER
		select {
		case complete := <-v.complete:
			v.pending = false
			complete()
		default:
		}
		v.refresh()
		v.offerPlacement()
		return 0
	case 0x10: // WM_CLOSE
		if v.pending || v.installer.snapshotState().Status == "running" {
			v.alert(v.tr("Wait for the current operation to finish.", "Wacht tot de huidige actie is afgerond."), 0x40)
			return 0
		}
		destroyWindow.Call(hwnd)
		return 0
	case 0x02: // WM_DESTROY
		user32.NewProc("KillTimer").Call(hwnd, 1)
		user32.NewProc("PostQuitMessage").Call(0)
		return 0
	}
	result, _, _ := defWindowProc.Call(hwnd, message, wParam, lParam)
	return result
}
