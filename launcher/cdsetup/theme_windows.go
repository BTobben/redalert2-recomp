package main

import (
	"bytes"
	_ "embed"
	"image/jpeg"
	"syscall"
	"unsafe"
)

// Resized from the setup wizard's existing ui/steel.webp. JPEG uses Go's
// standard library, so the Windows wizard can render it offline on any PC.
//
//go:embed wizard_steel.jpg
var wizardSteel []byte

// Win32 COLORREF stores the red channel in the least significant byte.
func rgb(r, g, b uint32) uint32 { return r | g<<8 | b<<16 }

var (
	setupBase   = rgb(31, 26, 26)
	setupCard   = rgb(43, 36, 35)
	setupField  = rgb(29, 24, 24)
	setupLine   = rgb(93, 73, 62)
	setupCopper = rgb(167, 112, 82)
	setupText   = rgb(249, 235, 219)
	setupMuted  = rgb(199, 178, 162)
	setupDim    = rgb(160, 140, 128)
	setupAmber  = rgb(255, 207, 135)

	beginPaint      = user32.NewProc("BeginPaint")
	endPaint        = user32.NewProc("EndPaint")
	getWindowRect   = user32.NewProc("GetWindowRect")
	isWindowVisible = user32.NewProc("IsWindowVisible")
	mapWindowPoints = user32.NewProc("MapWindowPoints")
	fillRect        = user32.NewProc("FillRect")
	frameRect       = user32.NewProc("FrameRect")
	drawText        = user32.NewProc("DrawTextW")
	invalidate      = user32.NewProc("InvalidateRect")
	selectObject    = gdi32.NewProc("SelectObject")
	setTextColor    = gdi32.NewProc("SetTextColor")
	setBkColor      = gdi32.NewProc("SetBkColor")
	setBkMode       = gdi32.NewProc("SetBkMode")
	setDCBrushColor = gdi32.NewProc("SetDCBrushColor")
	setStretchMode  = gdi32.NewProc("SetStretchBltMode")
	stretchDIBits   = gdi32.NewProc("StretchDIBits")
	gradientFill    = syscall.NewLazyDLL("msimg32.dll").NewProc("GradientFill")
)

type winPaint struct {
	dc                 uintptr
	erase              int32
	rect               winRect
	restore, incUpdate int32
	reserved           [32]byte
}

type winDrawItem struct {
	controlType, controlID, itemID, action, state uint32
	window, dc                                    uintptr
	rect                                          winRect
	itemData                                      uintptr
}

type bitmapHeader struct {
	size                     uint32
	width, height            int32
	planes, bits             uint16
	compression, sizeImage   uint32
	xPixelsPerM, yPixelsPerM int32
	used, important          uint32
}

type gradientVertex struct {
	x, y                    int32
	red, green, blue, alpha uint16
}

type setupTheme struct {
	dcBrush, fieldBrush, baseBrush, cardBrush uintptr
	wordmark, numeral, buttonFont             uintptr
	homeWordmark, homeNumeral                 uintptr
	header                                    bitmapHeader
	steel                                     []byte
}

func useHighContrast() bool {
	info := struct {
		size, flags uint32
		scheme      uintptr
	}{}
	info.size = uint32(unsafe.Sizeof(info))
	ok, _, _ := user32.NewProc("SystemParametersInfoW").Call(0x42, uintptr(info.size), uintptr(unsafe.Pointer(&info)), 0)
	return ok != 0 && info.flags&1 != 0
}

func createWizardFont(dpi, points int, weight uintptr, face string) uintptr {
	return createSetupFont(dpi, points, weight, 0, face)
}

func createSetupFont(dpi, points int, weight, italic uintptr, face string) uintptr {
	font, _, _ := gdi32.NewProc("CreateFontW").Call(
		uintptr(-points*dpi/72), 0, 0, 0, weight, italic, 0, 0, 1, 0, 0, 0, 0, uintptr(unsafe.Pointer(wide(face))))
	return font
}

func newSetupTheme(dpi int) *setupTheme {
	if useHighContrast() {
		return nil
	}
	dcBrush, _, _ := gdi32.NewProc("GetStockObject").Call(18) // DC_BRUSH
	newBrush := gdi32.NewProc("CreateSolidBrush")
	field, _, _ := newBrush.Call(uintptr(setupField))
	base, _, _ := newBrush.Call(uintptr(setupBase))
	card, _, _ := newBrush.Call(uintptr(setupCard))
	theme := &setupTheme{
		dcBrush: dcBrush, fieldBrush: field, baseBrush: base, cardBrush: card,
		wordmark:     createWizardFont(dpi, 25, 800, "Segoe UI"),
		numeral:      createWizardFont(dpi, 59, 900, "Segoe UI"),
		buttonFont:   createWizardFont(dpi, 9, 650, "Segoe UI"),
		homeWordmark: createSetupFont(dpi, 41, 900, 1, "Segoe UI"),
		homeNumeral:  createSetupFont(dpi, 78, 900, 1, "Segoe UI"),
	}
	if dcBrush == 0 || field == 0 || base == 0 || card == 0 {
		theme.close()
		return nil
	}
	if source, err := jpeg.Decode(bytes.NewReader(wizardSteel)); err == nil {
		size := source.Bounds()
		theme.header = bitmapHeader{size: 40, width: int32(size.Dx()), height: -int32(size.Dy()), planes: 1, bits: 32}
		theme.steel = make([]byte, size.Dx()*size.Dy()*4)
		i := 0
		for y := size.Min.Y; y < size.Max.Y; y++ {
			for x := size.Min.X; x < size.Max.X; x++ {
				r, g, b, _ := source.At(x, y).RGBA()
				theme.steel[i], theme.steel[i+1], theme.steel[i+2] = byte(b>>9), byte((g*49/100)>>8), byte((r*54/100)>>8)
				i += 4
			}
		}
	}
	return theme
}

func (t *setupTheme) close() {
	deleteObject := gdi32.NewProc("DeleteObject")
	for _, handle := range []uintptr{t.fieldBrush, t.baseBrush, t.cardBrush, t.wordmark, t.numeral, t.buttonFont, t.homeWordmark, t.homeNumeral} {
		if handle != 0 {
			deleteObject.Call(handle)
		}
	}
}

func (t *setupTheme) styleWindow(window uintptr) {
	setAttribute := syscall.NewLazyDLL("dwmapi.dll").NewProc("DwmSetWindowAttribute")
	if setAttribute.Find() == nil {
		caption, text := setupBase, setupText
		setAttribute.Call(window, 35, uintptr(unsafe.Pointer(&caption)), 4) // DWMWA_CAPTION_COLOR
		setAttribute.Call(window, 36, uintptr(unsafe.Pointer(&text)), 4)    // DWMWA_TEXT_COLOR
	}
}

func (t *setupTheme) fill(dc uintptr, rect winRect, color uint32) {
	setDCBrushColor.Call(dc, uintptr(color))
	fillRect.Call(dc, uintptr(unsafe.Pointer(&rect)), t.dcBrush)
}

func (t *setupTheme) frame(dc uintptr, rect winRect, color uint32) {
	setDCBrushColor.Call(dc, uintptr(color))
	frameRect.Call(dc, uintptr(unsafe.Pointer(&rect)), t.dcBrush)
}

func shade(dc uintptr, rect winRect, from, to uint32) {
	vertex := func(x, y int32, color uint32) gradientVertex {
		return gradientVertex{x, y, uint16(color&255) << 8, uint16(color>>8&255) << 8, uint16(color>>16&255) << 8, 0}
	}
	vertices := [2]gradientVertex{vertex(rect.left, rect.top, from), vertex(rect.right, rect.bottom, to)}
	mesh := [2]uint32{0, 1}
	gradientFill.Call(dc, uintptr(unsafe.Pointer(&vertices)), 2, uintptr(unsafe.Pointer(&mesh)), 1, 1)
}

const centeredText = 0x1 | 0x4 | 0x20 | 0x800

func label(dc, font uintptr, rect winRect, text string, color uint32, format uintptr) {
	if font != 0 {
		saved, _, _ := selectObject.Call(dc, font)
		defer selectObject.Call(dc, saved)
	}
	setTextColor.Call(dc, uintptr(color))
	setBkMode.Call(dc, 1) // TRANSPARENT
	drawText.Call(dc, uintptr(unsafe.Pointer(wide(text))), ^uintptr(0), uintptr(unsafe.Pointer(&rect)), format)
}

func (v *winWizard) paintSetup(hwnd uintptr) {
	var paint winPaint
	dc, _, _ := beginPaint.Call(hwnd, uintptr(unsafe.Pointer(&paint)))
	defer endPaint.Call(hwnd, uintptr(unsafe.Pointer(&paint)))
	if dc == 0 {
		return
	}
	var area winRect
	getClientRect.Call(hwnd, uintptr(unsafe.Pointer(&area)))
	t := v.theme
	t.fill(dc, area, setupBase)
	hero := int32(v.px(v.heroWidth))
	if v.page == 0 {
		top := int32(v.px(49))
		v.paintSteel(dc, winRect{0, top, hero, area.bottom})
		panel := winRect{hero, top, area.right, area.bottom}
		shade(dc, panel, rgb(61, 54, 51), setupBase)
		for y := top; y < area.bottom; y += int32(v.px(5)) {
			t.fill(dc, winRect{hero, y, area.right, y + 1}, setupLine)
		}
		t.fill(dc, winRect{hero, top, hero + 2, area.bottom}, setupCopper)
		v.paintMeter(dc, winRect{hero + int32(v.px(17)), top + int32(v.px(14)), area.right - int32(v.px(17)), top + int32(v.px(101))})
	} else if hero != 0 {
		v.paintSteel(dc, winRect{0, 0, hero, area.bottom})
		t.fill(dc, winRect{hero - 1, 0, hero, area.bottom}, setupCopper)
	}
	t.fill(dc, winRect{0, 0, area.right, int32(v.px(3))}, setupCopper)
	t.fill(dc, winRect{0, area.bottom - int32(v.px(4)), area.right, area.bottom}, rgb(136, 47, 36))
	if v.page == homeMedia {
		v.frameSetupFields(dc, mediaAlliedPath, mediaSovietPath, maintenancePath)
	}
	if v.page != homeInstall && v.page != homeUpdate {
		return
	}
	m := int32(v.px(14))
	for _, bounds := range [][2]int{{109, 281}, {289, 412}} {
		card := winRect{hero + m, int32(v.px(bounds[0])), area.right - m, int32(v.px(bounds[1]))}
		t.fill(dc, card, setupCard)
		t.frame(dc, card, setupLine)
	}
	if hero == 0 {
		start := area.right - int32(v.px(294))
		rect := winRect{start, int32(v.px(21)), start + int32(v.px(135)), int32(v.px(46))}
		shade(dc, rect, rgb(64, 46, 40), rgb(39, 27, 26))
		t.frame(dc, rect, setupLine)
		label(dc, t.buttonFont, rect, "RED ALERT 2", setupAmber, centeredText)
	}
	v.frameSetupFields(dc, alliedPath, sovietPath, patchPath, hdSource, logControl)
}

func (v *winWizard) frameSetupFields(dc uintptr, ids ...uintptr) {
	for _, id := range ids {
		ctrl := v.controls[id]
		visible, _, _ := isWindowVisible.Call(uintptr(ctrl))
		if visible == 0 {
			continue
		}
		var field winRect
		getWindowRect.Call(uintptr(ctrl), uintptr(unsafe.Pointer(&field)))
		mapWindowPoints.Call(0, v.window, uintptr(unsafe.Pointer(&field)), 2)
		field.left, field.top, field.right, field.bottom = field.left-1, field.top-1, field.right+1, field.bottom+1
		v.theme.frame(dc, field, setupCopper)
	}
}

func (v *winWizard) paintSteel(dc uintptr, rect winRect) {
	t := v.theme
	t.fill(dc, rect, rgb(41, 34, 33))
	width, height := rect.right-rect.left, rect.bottom-rect.top
	if len(t.steel) != 0 && width > 0 && height > 0 {
		w, h := t.header.width, -t.header.height
		srcW, srcH := w, height*w/width
		if srcH > h {
			srcW, srcH = width*h/height, h
		}
		setStretchMode.Call(dc, 4) // HALFTONE
		stretchDIBits.Call(dc, uintptr(rect.left), uintptr(rect.top), uintptr(width), uintptr(height),
			uintptr((w-srcW)/2), uintptr((h-srcH)/2), uintptr(srcW), uintptr(srcH),
			uintptr(unsafe.Pointer(&t.steel[0])), uintptr(unsafe.Pointer(&t.header)), 0, 0x00cc0020)
	}
	inset := int32(v.px(12))
	t.frame(dc, winRect{rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset}, rgb(111, 90, 72))
	top := rect.top + (height-int32(v.px(158)))/2
	plaque := winRect{inset + int32(v.px(8)), top, rect.right - inset - int32(v.px(8)), top + int32(v.px(158))}
	metal := winRect{plaque.left + 2, plaque.top + 2, plaque.right - 2, plaque.bottom - 3}
	if v.page != 0 {
		t.fill(dc, plaque, rgb(15, 11, 12))
		shade(dc, metal, rgb(61, 43, 43), rgb(32, 19, 21))
		t.frame(dc, plaque, setupCopper)
	}
	word := winRect{metal.left, top + int32(v.px(16)), metal.right, top + int32(v.px(59))}
	number := winRect{metal.left, word.bottom, metal.right, top + int32(v.px(139))}
	wordFont, numberFont := t.wordmark, t.numeral
	shadow := int32(v.px(2))
	if v.page == 0 {
		wordFont, numberFont = t.homeWordmark, t.homeNumeral
		word.top, word.bottom = top-8, top+int32(v.px(57))
		number.top, number.bottom = word.bottom, top+int32(v.px(156))
		shadow = int32(v.px(4))
	}
	for _, text := range []struct {
		rect  winRect
		font  uintptr
		name  string
		color uint32
	}{
		{word, wordFont, "RED ALERT", setupAmber},
		{number, numberFont, "2", rgb(255, 104, 76)},
	} {
		offset := text.rect
		offset.top, offset.bottom = offset.top+shadow, offset.bottom+shadow
		label(dc, text.font, offset, text.name, rgb(15, 10, 10), centeredText)
		label(dc, text.font, text.rect, text.name, text.color, centeredText)
	}
}

func (v *winWizard) paintMeter(dc uintptr, rect winRect) {
	t := v.theme
	t.fill(dc, rect, rgb(28, 22, 21))
	t.frame(dc, rect, setupCopper)
	inset := int32(v.px(10))
	glass := winRect{rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset}
	shade(dc, glass, rgb(127, 51, 32), rgb(231, 173, 100))
	t.frame(dc, glass, setupLine)
	for x := glass.left + int32(v.px(7)); x < glass.right-3; x += int32(v.px(10)) {
		t.fill(dc, winRect{x, glass.bottom - int32(v.px(16)), x + 1, glass.bottom - 1}, rgb(98, 56, 38))
	}
	x := (glass.left + glass.right) / 2
	move := gdi32.NewProc("MoveToEx")
	line := gdi32.NewProc("LineTo")
	move.Call(dc, uintptr(x-int32(v.px(15))), uintptr(glass.top+int32(v.px(10))), 0)
	line.Call(dc, uintptr(x+int32(v.px(5))), uintptr(glass.bottom-1))
}

func (t *setupTheme) colors(dc uintptr, background, foreground uint32, brush uintptr) uintptr {
	setTextColor.Call(dc, uintptr(foreground))
	setBkColor.Call(dc, uintptr(background))
	return brush
}

func (v *winWizard) drawSetupControl(draw *winDrawItem) bool {
	t := v.theme
	switch draw.controlType {
	case 4: // ODT_BUTTON
		v.drawSetupButton(draw)
	case 3: // ODT_COMBOBOX
		v.drawSetupChoice(draw)
	default:
		return false
	}
	if draw.state&0x210 == 0x10 { // ODS_FOCUS without ODS_NOFOCUSRECT
		rect := draw.rect
		rect.left, rect.top, rect.right, rect.bottom = rect.left+3, rect.top+3, rect.right-3, rect.bottom-3
		t.frame(draw.dc, rect, setupAmber)
	}
	return true
}

func (v *winWizard) drawSetupButton(draw *winDrawItem) {
	t, rect := v.theme, draw.rect
	top, bottom := rgb(72, 59, 54), rgb(49, 39, 38)
	border, text := rgb(118, 97, 82), setupText
	if id := uintptr(draw.controlID); id == primaryAction || id >= homeInstall && id <= homeExit || id == serialSave || id == uninstallApply || id == mediaApply {
		top, bottom = rgb(158, 53, 38), rgb(78, 20, 20)
		border, text = setupCopper, setupAmber
	}
	if draw.state&4 != 0 { // ODS_DISABLED
		top, bottom = rgb(58, 46, 45), rgb(43, 34, 34)
		border, text = rgb(88, 77, 74), rgb(186, 171, 163)
	} else if draw.state&1 != 0 { // ODS_SELECTED
		top, bottom = bottom, top
	}
	t.fill(draw.dc, rect, rgb(20, 14, 14))
	inside := winRect{rect.left + 1, rect.top + 1, rect.right - 1, rect.bottom - 2}
	shade(draw.dc, inside, top, bottom)
	t.frame(draw.dc, inside, border)
	inside.left, inside.right = inside.left+4, inside.right-4
	label(draw.dc, t.buttonFont, inside, winControl(draw.window).text(), text, centeredText|0x8000)
}

func (v *winWizard) drawSetupChoice(draw *winDrawItem) {
	t := v.theme
	bg, text := setupField, setupText
	if draw.state&1 != 0 { // ODS_SELECTED
		bg, text = rgb(95, 55, 39), setupAmber
	}
	if draw.state&4 != 0 {
		text = setupDim
	}
	t.fill(draw.dc, draw.rect, bg)
	if draw.itemID == ^uint32(0) {
		return
	}
	length := winControl(draw.window).send(0x149, uintptr(draw.itemID), 0) // CB_GETLBTEXTLEN
	if length > 32767 {
		return
	}
	buf := make([]uint16, length+1)
	sendMessage.Call(draw.window, 0x148, uintptr(draw.itemID), uintptr(unsafe.Pointer(&buf[0]))) // CB_GETLBTEXT
	rect := draw.rect
	rect.left += int32(v.px(6))
	label(draw.dc, v.font, rect, syscall.UTF16ToString(buf), text, 0x4|0x20|0x800|0x8000)
}
