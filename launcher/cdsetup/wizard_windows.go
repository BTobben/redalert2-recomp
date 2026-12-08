package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

const (
	titleControl = iota + 1000
	modeInstall
	modeUpdate
	languageControl
	introControl
	alliedLabel
	alliedPath
	alliedFolder
	alliedImage
	sovietLabel
	sovietPath
	sovietFolder
	sovietImage
	patchLabel
	patchPath
	patchBrowse
	copyAllied
	locationLabel
	location
	chooseLocation
	resolutionLabel
	resolutionControl
	samplingLabel
	samplingControl
	filterLabel
	filterControl
	windowLabel
	windowControl
	displaySave
	capturePreset
	placementButton
	hdLabel
	hdMethod
	hdSourceLabel
	hdSource
	hdBrowse
	hdTerrain
	hdMenu
	hdPrepare
	hdOpen
	primaryAction
	playButton
	closeButton
	statusControl
	progressControl
	logControl
	fullLog
	logLabel
	homeInstall
	homeUpdate
	homeSerial
	homeMedia
	homeUninstall
	homeExit
	homeBack
	maintenancePath
	maintenanceBrowse
	serialField
	serialSave
	mediaAllied
	mediaSoviet
	mediaClear
	uninstallApply
	mediaAlliedLabel
	mediaAlliedPath
	mediaSovietLabel
	mediaSovietPath
	mediaTargetLabel
	mediaApply
	updateMedia
)

type winWizard struct {
	installer                           *installer
	instance, window, font, headingFont uintptr
	dpi, heroWidth                      int
	theme                               *setupTheme
	dutch, updating, pending, captured  bool
	complete                            chan func()
	controls                            map[uintptr]winControl
	verified                            updateLocationInfo
	locationInput                       string
	locationDue                         time.Time
	locationChecking, locationSelected  bool
	locationResults                     chan locationResult
	lastStatus, lastLog                 string
	message                             string
	lastJob                             int64
	appliedJob                          bool
	pickingMedia                        bool
	page                                uintptr
	mediaFromUpdate                     bool
	placementOffered                    map[string]bool
}

type controlDef struct {
	id             uintptr
	class          string
	english, dutch string
	style, exStyle uintptr
}

var wizardControls = []controlDef{
	{titleControl, "STATIC", "", "", 0x4000, 0},
	{modeInstall, "BUTTON", "Install", "Installeren", wsTabStop | wsGroup | 9, 0},
	{modeUpdate, "BUTTON", "Update", "Updaten", wsTabStop | 9, 0},
	{languageControl, "COMBOBOX", "", "", wsTabStop | wsGroup | wsVScroll | 3, 0},
	{introControl, "STATIC", "", "", 0, 0},
	{alliedLabel, "STATIC", "Allied CD", "Allied-cd", 0, 0},
	{alliedPath, "EDIT", "", "", wsTabStop | 0x80, wsExClientEdge},
	{alliedFolder, "BUTTON", "Folder…", "Map…", wsTabStop, 0},
	{alliedImage, "BUTTON", "Disc image…", "Cd-image…", wsTabStop, 0},
	{sovietLabel, "STATIC", "Soviet CD", "Soviet-cd", 0, 0},
	{sovietPath, "EDIT", "", "", wsTabStop | 0x80, wsExClientEdge},
	{sovietFolder, "BUTTON", "Folder…", "Map…", wsTabStop, 0},
	{sovietImage, "BUTTON", "Disc image…", "Cd-image…", wsTabStop, 0},
	{patchLabel, "STATIC", "Official 1.006 patch (optional)", "Officiële 1.006-patch (optioneel)", 0, 0},
	{patchPath, "EDIT", "", "", wsTabStop | 0x80, wsExClientEdge},
	{patchBrowse, "BUTTON", "Choose patch…", "Patch kiezen…", wsTabStop, 0},
	{copyAllied, "BUTTON", "Copy Allied CD for a single drive", "Allied-cd inlezen voor één cd-station", wsTabStop, 0},
	{locationLabel, "STATIC", "Existing Recomp folder", "Bestaande Recomp-map", 0, 0},
	{location, "COMBOBOX", "", "", wsTabStop | wsVScroll | 2 | 0x40, 0},
	{chooseLocation, "BUTTON", "Browse…", "Bladeren…", wsTabStop, 0},
	{resolutionLabel, "STATIC", "Battlefield resolution", "Slagveldresolutie", 0, 0},
	{resolutionControl, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
	{samplingLabel, "STATIC", "Supersampling", "Supersampling", 0, 0},
	{samplingControl, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
	{filterLabel, "STATIC", "Image filter", "Beeldfilter", 0, 0},
	{filterControl, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
	{windowLabel, "STATIC", "Window mode", "Venstermodus", 0, 0},
	{windowControl, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
	{displaySave, "BUTTON", "Save display settings", "Beeldinstellingen opslaan", wsTabStop, 0},
	{capturePreset, "BUTTON", "Lossless Scaling preset", "Lossless Scaling-profiel", wsTabStop, 0},
	{placementButton, "BUTTON", "Folder and shortcuts…", "Programmamap en snelkoppelingen…", wsTabStop, 0},
	{hdLabel, "STATIC", "HD artwork", "HD-artwork", 0, 0},
	{hdMethod, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
	{hdSourceLabel, "STATIC", "Custom PNG folder (optional)", "Eigen PNG-map (optioneel)", 0, 0},
	{hdSource, "EDIT", "", "", wsTabStop | 0x80, wsExClientEdge},
	{hdBrowse, "BUTTON", "Browse…", "Bladeren…", wsTabStop, 0},
	{hdTerrain, "BUTTON", "Terrain previews", "Terreinproeven", wsTabStop | 3, 0},
	{hdMenu, "BUTTON", "Menu preview", "Menuproef", wsTabStop | 3, 0},
	{hdPrepare, "BUTTON", "Prepare artwork", "Artwork voorbereiden", wsTabStop, 0},
	{hdOpen, "BUTTON", "Open previews", "Beeldproeven openen", wsTabStop, 0},
	{primaryAction, "BUTTON", "Install", "Installeren", wsTabStop | 1, 0},
	{playButton, "BUTTON", "Play", "Spelen", wsTabStop, 0},
	{closeButton, "BUTTON", "Close", "Sluiten", wsTabStop, 0},
	{statusControl, "STATIC", "", "", 0x4000, 0},
	{progressControl, "msctls_progress32", "", "", 0, 0},
	{logControl, "EDIT", "", "", wsTabStop | wsVScroll | 4 | 0x40 | 0x800, wsExClientEdge},
	{fullLog, "BUTTON", "Open setup.log", "Setup.log openen", wsTabStop, 0},
	{logLabel, "STATIC", "Build log", "Bouwlog", 0, 0},
	{homeInstall, "BUTTON", "Install", "Installeren", wsTabStop, 0},
	{homeUpdate, "BUTTON", "Update", "Updaten", wsTabStop, 0},
	{homeSerial, "BUTTON", "Assign serial key", "Serienummer toewijzen", wsTabStop, 0},
	{homeMedia, "BUTTON", "Bind CD image", "Cd-image koppelen", wsTabStop, 0},
	{homeUninstall, "BUTTON", "Uninstall", "Verwijderen", wsTabStop, 0},
	{homeExit, "BUTTON", "Exit", "Afsluiten", wsTabStop, 0},
	{homeBack, "BUTTON", "Back to main menu", "Terug naar hoofdmenu", wsTabStop, 0},
	{maintenancePath, "EDIT", "", "", wsTabStop | 0x80, wsExClientEdge},
	{maintenanceBrowse, "BUTTON", "Browse…", "Map kiezen…", wsTabStop, 0},
	{serialField, "EDIT", "", "", wsTabStop | 0xa0, wsExClientEdge}, // ES_PASSWORD | ES_AUTOHSCROLL
	{serialSave, "BUTTON", "Save serial key", "Serienummer opslaan", wsTabStop, 0},
	{mediaAllied, "BUTTON", "Choose Allied image…", "Allied-image kiezen…", wsTabStop, 0},
	{mediaSoviet, "BUTTON", "Choose Soviet image…", "Soviet-image kiezen…", wsTabStop, 0},
	{mediaClear, "BUTTON", "Clear bindings", "Koppelingen wissen", wsTabStop, 0},
	{uninstallApply, "BUTTON", "Move to recovery folder", "Naar herstelmap verplaatsen", wsTabStop, 0},
	{mediaAlliedLabel, "STATIC", "Allied image", "Allied-image", 0, 0},
	{mediaAlliedPath, "EDIT", "", "", wsTabStop | 0x880, wsExClientEdge}, // ES_READONLY | ES_AUTOHSCROLL
	{mediaSovietLabel, "STATIC", "Soviet image", "Soviet-image", 0, 0},
	{mediaSovietPath, "EDIT", "", "", wsTabStop | 0x880, wsExClientEdge},
	{mediaTargetLabel, "STATIC", "Recomp installation folder", "Recomp-installatiemap", 0, 0},
	{mediaApply, "BUTTON", "Add CD data to game", "Cd-bestanden toevoegen", wsTabStop, 0},
	{updateMedia, "BUTTON", "Bind CD images…", "Cd-images koppelen…", wsTabStop, 0},
}

func (v *winWizard) px(x int) int { return (x*v.dpi + 48) / 96 }
func (v *winWizard) tr(english, dutch string) string {
	if v.dutch {
		return dutch
	}
	return english
}
func (v *winWizard) createControls() error {
	for _, def := range wizardControls {
		style, exStyle := def.style, def.exStyle
		if v.theme != nil {
			if def.class == "EDIT" {
				exStyle &^= wsExClientEdge
			}
			switch {
			case def.class == "BUTTON" && style&15 <= 1:
				style = style&^15 | 11 // BS_OWNERDRAW
			case def.class == "COMBOBOX":
				style |= 0x10 | 0x200 // CBS_OWNERDRAWFIXED | CBS_HASSTRINGS
			}
		}
		handle, _, err := createWindow.Call(exStyle, uintptr(unsafe.Pointer(wide(def.class))), uintptr(unsafe.Pointer(wide(v.tr(def.english, def.dutch)))),
			wsChild|wsVisible|style, 0, 0, 0, 0, v.window, def.id, v.instance, 0)
		if handle == 0 {
			return fmt.Errorf("CreateWindowExW (%s): %w", def.class, err)
		}
		ctrl := winControl(handle)
		v.controls[def.id] = ctrl
		font := v.font
		if def.id == titleControl {
			font = v.headingFont
		}
		ctrl.send(wmSetFont, font, 0)
		if v.theme != nil {
			switch def.class {
			case "COMBOBOX":
				ctrl.send(0x153, ^uintptr(0), uintptr(v.px(20))) // CB_SETITEMHEIGHT, selection
				ctrl.send(0x153, 0, uintptr(v.px(24)))
			case "EDIT":
				inset := uintptr(v.px(6))
				ctrl.send(0xd3, 3, inset|(inset<<16)) // EM_SETMARGINS
			}
			// The themed checkbox/radio renderer uses system label colours over our
			// custom background. Classic controls honour WM_CTLCOLORSTATIC.
			isToggle := def.id == modeInstall || def.id == modeUpdate || def.id == hdTerrain || def.id == hdMenu
			if isToggle || def.id == progressControl {
				setTheme := syscall.NewLazyDLL("uxtheme.dll").NewProc("SetWindowTheme")
				setTheme.Call(handle, uintptr(unsafe.Pointer(wide(""))), uintptr(unsafe.Pointer(wide(""))))
			}
			if def.id == progressControl {
				ctrl.send(0x409, 0, uintptr(setupCopper)) // PBM_SETBARCOLOR
				ctrl.send(0x2001, 0, uintptr(setupField)) // PBM_SETBKCOLOR
			}
		}
	}
	v.fill(languageControl, []string{"English", "Nederlands"})
	if v.dutch {
		v.controls[languageControl].send(cbSetCurSel, 1, 0)
	}
	state := v.installer.snapshotState()
	preferred := state.Preferred
	if preferred == "" && len(state.Candidates) > 0 {
		preferred = state.Candidates[0]
	}
	if preferred != "" {
		v.controls[location].addOption(preferred)
	}
	for _, path := range state.Candidates {
		if !strings.EqualFold(path, preferred) {
			v.controls[location].addOption(path)
		}
	}
	v.setLocationText(preferred)
	for i, id := range []uintptr{alliedPath, sovietPath} {
		v.controls[id].set(state.Discs[i])
	}
	v.controls[serialField].send(0x00c5, 64, 0) // EM_SETLIMITTEXT
	v.localize()
	return nil
}

func (v *winWizard) setLocationText(path string) {
	c := v.controls[location]
	c.set(path)
	c.send(0x142, 0, 0) // CB_SETEDITSEL: leave detected and browsed paths unselected
}

func (v *winWizard) fill(id uintptr, options []string) {
	c := v.controls[id]
	selected := c.send(cbGetCurSel, 0, 0)
	c.send(0x14b, 0, 0) // CB_RESETCONTENT
	for _, value := range options {
		c.addOption(value)
	}
	if selected >= uintptr(len(options)) {
		selected = 0
	}
	c.send(cbSetCurSel, selected, 0)
}

var filters = []string{"", "sharp", "smooth", "nearest", "integer", "crt"}
var windowModes = []string{"", "0", "1"}
var methods = []string{"auto", "cpu", "learned", "vulkan", "off"}

func (v *winWizard) localize() {
	for _, def := range wizardControls {
		if def.english != "" {
			v.controls[def.id].set(v.tr(def.english, def.dutch))
		}
	}
	keep := v.tr("Keep current", "Huidige behouden")
	v.fill(resolutionControl, append([]string{keep, v.tr("Automatic", "Automatisch"),
		v.tr("Detected display", "Gedetecteerd scherm")}, resolutions[3:]...))
	v.fill(samplingControl, []string{keep, "1×", "2×", "4×", "8×"})
	v.fill(filterControl, []string{keep, "Sharp", "Smooth", "Nearest", "Integer", "CRT"})
	v.fill(windowControl, []string{keep, v.tr("Windowed", "Venster"), v.tr("Fullscreen", "Volledig scherm")})
	v.fill(hdMethod, []string{v.tr("Automatic (recommended)", "Automatisch (aanbevolen)"), "Scale2x · CPU",
		v.tr("Compact filter · CPU", "Lichtgewicht filter · CPU"), "Real-ESRGAN · Vulkan", v.tr("Skip HD artwork", "HD-artwork overslaan")})
	v.lastStatus = ""
}

func (v *winWizard) move(id uintptr, x, y, w, h int) {
	moveWindow.Call(uintptr(v.controls[id]), uintptr(v.px(x)), uintptr(v.px(y)), uintptr(v.px(w)), uintptr(v.px(h)), 1)
}

func (v *winWizard) layout() {
	if v.controls[logControl] == 0 {
		return
	}
	var client winRect
	getClientRect.Call(v.window, uintptr(unsafe.Pointer(&client)))
	width, height := int(client.right)*96/v.dpi, int(client.bottom)*96/v.dpi
	if v.page != homeInstall && v.page != homeUpdate {
		v.layoutMenu(width, height)
		return
	}
	v.heroWidth = 0
	if v.theme != nil && width >= 900 {
		v.heroWidth = min(280, width-666)
	}
	const margin = 25
	left, right := v.heroWidth+margin, width-margin
	row := right - left
	headingWidth := row - 135
	if v.theme != nil && v.heroWidth == 0 {
		headingWidth -= 141
	}
	v.move(titleControl, left, 14, headingWidth, 38)
	v.move(languageControl, right-120, 22, 120, 165)
	v.move(homeBack, left, 55, 187, 27)
	v.move(introControl, left, 86, row, 19)
	for i, line := range [][4]uintptr{{alliedLabel, alliedPath, alliedFolder, alliedImage}, {sovietLabel, sovietPath, sovietFolder, sovietImage}, {patchLabel, patchPath, 0, patchBrowse}} {
		y := 119 + i*44
		v.move(line[0], left, y, row, 16)
		two := line[2] != 0
		fieldWidth := row - 132
		if two {
			fieldWidth -= 112
		}
		v.move(line[1], left, y+17, fieldWidth, 22)
		if two {
			v.move(line[2], right-236, y+17, 104, 24)
		}
		v.move(line[3], right-124, y+17, 124, 24)
	}
	v.move(locationLabel, left, 121, row, 16)
	v.move(location, left, 138, row-132, 190)
	v.move(chooseLocation, right-124, 138, 124, 24)
	v.move(copyAllied, left, 253, 270, 22)
	for i, line := range [][2]uintptr{{resolutionLabel, resolutionControl}, {samplingLabel, samplingControl}, {filterLabel, filterControl}, {windowLabel, windowControl}} {
		col := (row + 8) / 4
		v.move(line[0], left+i*col, 174, col-8, 18)
		v.move(line[1], left+i*col, 193, col-8, 227)
	}
	v.move(displaySave, left, 232, 183, 28)
	v.move(capturePreset, left+191, 232, 163, 28)
	if v.updating {
		v.move(placementButton, left+362, 232, row-362, 28)
		v.move(updateMedia, left, 264, 188, 23)
	} else {
		v.move(placementButton, right-249, 251, 249, 24)
	}
	v.move(hdLabel, left, 306, 137, 20)
	v.move(hdMethod, left+143, 302, row-143, 169)
	v.move(hdSourceLabel, left, 336, row, 17)
	v.move(hdSource, left, 354, row-126, 24)
	v.move(hdBrowse, right-118, 354, 118, 24)
	v.move(hdTerrain, left, 382, 131, 23)
	v.move(hdMenu, left+137, 382, 110, 23)
	v.move(hdPrepare, right-294, 382, 145, 24)
	v.move(hdOpen, right-141, 382, 141, 24)
	v.move(primaryAction, left, 426, 150, 34)
	v.move(playButton, left+158, 426, 100, 34)
	v.move(fullLog, left+266, 426, 142, 34)
	v.move(closeButton, right-104, 426, 104, 34)
	v.move(statusControl, left, 469, row, 20)
	v.move(progressControl, left, 490, row, 8)
	v.move(logLabel, left, 497, row, 18)
	v.move(logControl, left, 518, row, max(28, height-536))
	if v.theme != nil {
		invalidate.Call(v.window, 0, 0)
	}
}

func (v *winWizard) selection(id uintptr, choices []string) string {
	index := v.controls[id].send(cbGetCurSel, 0, 0)
	if index < uintptr(len(choices)) {
		return choices[index]
	}
	return choices[0]
}
func (v *winWizard) artworkOptions() hdRequest {
	return hdRequest{HDMethod: v.selection(hdMethod, methods), HDSource: strings.TrimSpace(v.controls[hdSource].text()),
		HDTerrain: v.controls[hdTerrain].checked(), HDMenu: v.controls[hdMenu].checked()}
}
func (v *winWizard) alert(text string, flags uintptr) uintptr {
	answer, _, _ := messageBox.Call(v.window, uintptr(unsafe.Pointer(wide(text))), uintptr(unsafe.Pointer(wide("Red Alert 2 Recomp Setup"))), flags)
	return answer
}

func (v *winWizard) async(operation func() func()) {
	v.pending = true
	v.message = v.tr("Working…", "Bezig…")
	v.refresh()
	go func() { v.complete <- operation() }()
}
func (v *winWizard) perform(operation func() error, success string) {
	v.async(func() func() {
		err := operation()
		return func() {
			v.message = success
			if err != nil {
				v.message = err.Error()
			}
		}
	})
}
func (v *winWizard) browse(kind string, field uintptr) {
	v.pickingMedia = true
	path, err := pickWindowsMedia(v.window, kind, !v.dutch)
	v.pickingMedia = false
	v.message = ""
	if err == nil {
		if field == location {
			v.setLocationText(path)
			v.observeLocation(time.Now(), true)
		} else {
			v.controls[field].set(path)
		}
		if field == alliedPath {
			v.captured = false
		}
	} else if !errors.Is(err, errCancelled) {
		v.message = err.Error()
	}
	focusWindow.Call(uintptr(v.controls[field]))
}
func (v *winWizard) target() string {
	if v.updating {
		if strings.TrimSpace(v.controls[location].text()) == v.locationInput {
			return v.verified.path
		}
		return ""
	}
	return v.installer.root
}
func (v *winWizard) displayOptions(path string, preset bool) updateRequest {
	if preset {
		return updateRequest{Path: path, Resolution: "1280x720", Window: "0", External: true}
	}
	return updateRequest{Path: path, Resolution: v.selection(resolutionControl, resolutions),
		Supersampling: v.selection(samplingControl, samplingLevels), Scale: v.selection(filterControl, filters),
		Window: v.selection(windowControl, windowModes)}
}

type locationResult struct {
	input string
	info  updateLocationInfo
}

// An editable combo box reports every keystroke. Give pasted or typed paths
// time to settle, and check a committed selection on the next timer tick.
func (v *winWizard) observeLocation(now time.Time, immediate bool) {
	input := strings.TrimSpace(v.controls[location].text())
	if input != v.locationInput {
		v.locationInput = input
		v.verified = updateLocationInfo{}
		v.locationDue = time.Time{}
		v.message = ""
		if input != "" {
			v.locationDue = now.Add(400 * time.Millisecond)
		}
	}
	if immediate && input != "" && !v.locationDue.IsZero() {
		v.locationDue = now
		v.message = ""
	}
}

func (v *winWizard) pollLocation(now time.Time, busy bool) {
	if v.updating {
		v.observeLocation(now, v.locationSelected)
		v.locationSelected = false
	}
	select {
	case result := <-v.locationResults:
		v.locationChecking = false
		if result.input == v.locationInput {
			v.verified = result.info
			v.locationDue = time.Time{}
		}
	default:
	}
	if !v.updating || busy || v.locationChecking || v.locationDue.IsZero() || now.Before(v.locationDue) {
		return
	}
	input := v.locationInput
	v.locationDue = time.Time{}
	v.locationChecking = true
	go func() {
		result := locationResult{input: input}
		if root, err := selectedRoot(input); err == nil {
			result.info = v.installer.updateLocation(root)
		}
		v.locationResults <- result
	}()
}

func (v *winWizard) locationStatus() string {
	if v.locationInput == "" {
		return ""
	}
	if v.locationChecking || !v.locationDue.IsZero() {
		return v.tr("Checking the Recomp folder…", "Recomp-map controleren…")
	}
	if v.verified.conflict != nil {
		return v.verified.conflict.Error()
	}
	if v.verified.path == "" {
		return v.tr("Choose a Recomp folder containing run_lift.py and game/game.exe.", "Kies een Recomp-map met run_lift.py en game/game.exe.")
	}
	if v.verified.count == 0 {
		return v.tr("Source files are up to date. You can rebuild.", "Bronbestanden zijn actueel. Je kunt opnieuw bouwen.")
	}
	return v.tr("Installation verified. Ready to update.", "Installatie gecontroleerd. Je kunt updaten.")
}

func (v *winWizard) selectUpdateFolder(path string) {
	v.updating = true
	v.page = homeUpdate
	v.layout()
	v.setLocationText(path)
	v.observeLocation(time.Now(), true)
}

func (v *winWizard) offerPlacement() {
	if (v.page != homeInstall && v.page != homeUpdate) || v.pending || v.pickingMedia {
		return
	}
	state := v.installer.snapshotState()
	// A verified folder can already be playable before the user has asked
	// for an update. Offer placement only for the build that just finished.
	if state.Status != "done" || state.HDOnly || state.Update != v.updating {
		return
	}
	path := v.target()
	if path == "" || !strings.EqualFold(path, state.Target) {
		return
	}
	playable := state.Ready
	if v.updating {
		playable = v.verified.playable
	}
	if playable && !v.placementOffered[strings.ToLower(path)] {
		v.managePlacement(path, true)
	}
}

func (v *winWizard) managePlacement(path string, automatic bool) {
	v.placementOffered[strings.ToLower(path)] = true
	previous := v.message
	v.async(func() func() {
		state := v.installer.snapshotState()
		plan, err := inspectPlacement(path, state.linkSource(path), !automatic || !(state.Update || state.folderDecided))
		playable := regularFile(hostPath(path))
		return func() {
			v.message = previous
			if err != nil && (plan == nil || plan.Destination == "") {
				v.message = err.Error()
				return
			}
			if !plan.Desktop && !plan.Menu && plan.Destination == "" {
				if !automatic {
					v.message = v.tr("No folder or shortcut changes needed.", "De programmamap en snelkoppelingen hoeven niet te worden aangepast.")
				}
				return
			}
			choice := placementRequest{Path: path}
			if plan.Existing {
				question := v.tr("A different Recomp installation already exists in your programs folder. Select that installation?",
					"Er staat al een andere Recomp-installatie in je programmamap. Wil je die installatie selecteren?")
				if v.alert(question+"\n\n"+plan.Destination, 0x124) == 6 {
					v.selectUpdateFolder(plan.Destination)
					return
				}
			} else if plan.Destination != "" {
				question := v.tr("Copy this installation to your programs folder? Your original folder stays available.",
					"Wil je deze installatie naar je programmamap kopiëren? De oorspronkelijke map blijft beschikbaar.")
				choice.Relocate = v.alert(question+"\n\n"+plan.Destination, 0x124) == 6
			}
			if plan.Desktop || choice.Relocate && playable {
				choice.Desktop = v.alert(v.tr("Create a desktop shortcut?", "Een bureaubladsnelkoppeling maken?"), 0x24) == 6
			}
			if plan.Menu || choice.Relocate && playable {
				choice.Menu = v.alert(v.tr("Create a Start menu shortcut?", "Een snelkoppeling in het Startmenu maken?"), 0x24) == 6
			}
			if !choice.Relocate && !choice.Desktop && !choice.Menu {
				return
			}
			v.async(func() func() {
				result, err := v.installer.placeInstallation(context.Background(), choice)
				return func() {
					if err != nil {
						v.message = err.Error()
						return
					}
					if choice.Relocate {
						destination := result["path"]
						v.placementOffered[strings.ToLower(destination)] = true
						v.selectUpdateFolder(destination)
						v.message = v.tr("The installation is now available in your programs folder.", "De installatie staat nu in je programmamap.")
					} else {
						v.message = v.tr("Shortcuts saved.", "Snelkoppelingen opgeslagen.")
					}
					if warning := result["warning"]; warning != "" {
						v.alert(warning, 0x30)
					}
				}
			})
		}
	})
}

// A location check only enables the action. Ask where to build once the user
// starts it, and keep cancellation separate from choosing the current folder.
func (v *winWizard) chooseBuildFolder(path string) (buildPlacement, bool) {
	offer := placementDestination(path)
	if offer.Destination == "" {
		return buildHere, true
	}
	question := v.tr("Copy the installation to this folder and build there? Your current folder will be kept.",
		"De installatie eerst naar deze map kopiëren en daar bouwen? Je huidige map blijft bewaard.")
	choice := copyThenBuild
	if offer.Existing {
		choice = buildExisting
		question = v.tr("Update the installation already in this folder?", "De bestaande installatie in deze map bijwerken?")
	}
	question += "\n\n" + offer.Destination + "\n\n" + v.tr("Choose No to build in the current folder:", "Met Nee bouw je in de huidige map:") + "\n" + path
	v.pickingMedia = true
	answer := v.alert(question, 0x123) // Yes / No / Cancel
	v.pickingMedia = false
	switch answer {
	case 6:
		return choice, true
	case 7:
		return buildHere, true
	default:
		return "", false
	}
}

func (v *winWizard) startBuild(choice buildPlacement, run func() error) {
	v.async(func() func() {
		err := run()
		state := v.installer.snapshotState()
		return func() {
			if err != nil {
				v.message = err.Error()
				return
			}
			if state.Update && !strings.EqualFold(v.target(), state.Target) {
				v.selectUpdateFolder(state.Target)
			}
			v.message = ""
		}
	})
	if choice == copyThenBuild {
		v.message = v.tr("Copying installation to the programs folder…", "Installatie naar de programmamap kopiëren…")
	}
}

func (v *winWizard) command(id uintptr) {
	if v.pickingMedia || v.pending || v.installer.snapshotState().Status == "running" {
		return
	}
	if c := v.controls[id]; c == 0 {
		return
	}
	ctrl := v.controls
	path := v.target()
	switch id {
	case homeInstall, homeUpdate, homeSerial, homeMedia, homeUninstall:
		v.openPage(id)
	case homeBack:
		if v.page == homeMedia && v.mediaFromUpdate {
			v.openPage(homeUpdate)
		} else {
			v.openPage(0)
		}
	case updateMedia:
		if path != "" {
			v.openPage(homeMedia)
			v.mediaFromUpdate = true
			v.controls[maintenancePath].set(path)
		}
	case homeExit:
		destroyWindow.Call(v.window)
		return
	case maintenanceBrowse:
		v.browse("installation", maintenancePath)
	case serialSave:
		path, key := strings.TrimSpace(ctrl[maintenancePath].text()), ctrl[serialField].text()
		ctrl[serialField].set("")
		v.perform(func() error { return v.installer.assignSerial(path, key) },
			v.tr("Serial saved locally. Start the updated game to use it.", "Serienummer lokaal opgeslagen. Start de bijgewerkte game om het te gebruiken."))
	case mediaAllied, mediaSoviet:
		v.bindImage(id == mediaSoviet)
	case mediaClear:
		v.saveDiscBinding(-1, "")
	case mediaApply:
		path := strings.TrimSpace(ctrl[maintenancePath].text())
		v.perform(func() error { return v.installer.addBoundMedia(path) },
			v.tr("CD data is ready. Restart Red Alert 2 to use it.", "Cd-bestanden staan klaar. Start Red Alert 2 opnieuw."))
	case uninstallApply:
		v.confirmUninstall()
	case languageControl:
		v.dutch = ctrl[id].send(cbGetCurSel, 0, 0) == 1
		v.localize()
	case closeButton:
		destroyWindow.Call(v.window)
		return
	case alliedFolder:
		v.browse("folder", alliedPath)
	case alliedImage:
		v.bindImage(false)
	case sovietFolder:
		v.browse("folder", sovietPath)
	case sovietImage:
		v.bindImage(true)
	case patchBrowse:
		v.browse("patch", patchPath)
	case hdBrowse:
		v.browse("hd-source", hdSource)
	case chooseLocation:
		v.browse("installation", location)
	case copyAllied:
		allied := strings.TrimSpace(ctrl[alliedPath].text())
		v.async(func() func() {
			err := v.installer.captureAllied(allied)
			return func() {
				if err != nil {
					v.message = err.Error()
					return
				}
				v.captured = true
				v.message = v.tr("Allied CD copied. Insert the Soviet CD.", "Allied-cd ingelezen. Plaats de Soviet-cd.")
				focusWindow.Call(uintptr(ctrl[sovietPath]))
			}
		})
	case displaySave, capturePreset:
		if path == "" {
			return
		}
		q := v.displayOptions(path, id == capturePreset)
		v.perform(func() error { _, _, err := v.installer.update(q, "api/display"); return err }, v.tr("Display settings saved.", "Beeldinstellingen opgeslagen."))
	case placementButton:
		if path != "" {
			v.managePlacement(path, false)
		}
	case hdPrepare:
		if path == "" {
			return
		}
		q := artworkRequest{hdRequest: v.artworkOptions()}
		if v.updating {
			q.Path = path
		}
		v.perform(func() error { return v.installer.startArtwork(q) }, "")
	case hdOpen:
		if path != "" {
			previewMissing := v.tr("Prepare an artwork preview first.", "Bereid eerst een beeldproef voor.")
			v.perform(func() error {
				directory := filepath.Join(path, hdCacheDir, "visual-previews")
				if _, err := os.Stat(directory); err != nil {
					return fmt.Errorf("%s", previewMissing)
				}
				return startExplorer(directory)
			}, "")
		}
	case fullLog:
		if path != "" {
			v.perform(func() error { return startExplorer(filepath.Join(path, "setup.log")) }, "")
		}
	case playButton:
		if path != "" {
			v.perform(func() error { return v.installer.play(path) }, "")
		}
	case primaryAction:
		opts := v.artworkOptions()
		if v.updating {
			if path == "" || v.verified.conflict != nil || v.locationChecking || !v.locationDue.IsZero() {
				return
			}
			q := v.displayOptions(path, false)
			q.hdRequest = opts
			choice, proceed := v.chooseBuildFolder(path)
			if !proceed {
				return
			}
			q.Placement = choice
			v.startBuild(choice, func() error {
				_, _, err := v.installer.update(q, "api/update")
				return err
			})
		} else {
			q := installRequest{Discs: [2]string{strings.TrimSpace(ctrl[alliedPath].text()), strings.TrimSpace(ctrl[sovietPath].text())},
				Reuse: v.installer.snapshotState().SourcesAvailable, UseSnapshot: v.captured, Patch: strings.TrimSpace(ctrl[patchPath].text()), hdRequest: opts}
			if q.Reuse {
				choice, proceed := v.chooseBuildFolder(path)
				if !proceed {
					return
				}
				q.Placement = choice
			}
			v.startBuild(q.Placement, func() error { return v.installer.install(q) })
		}
	}
	v.refresh()
}

func (v *winWizard) refresh() {
	if v.controls[logControl] == 0 {
		return
	}
	state := v.installer.snapshotState()
	busy := v.pending || state.Status == "running"
	if v.refreshMenu(state, busy) {
		return
	}
	v.pollLocation(time.Now(), busy)
	if state.StartedAt != v.lastJob {
		v.lastJob, v.appliedJob = state.StartedAt, false
	}
	if state.Status == "done" && !v.appliedJob {
		v.appliedJob = true
		if state.Update && !state.HDOnly && v.verified.path == state.Target {
			v.verified.playable = true
		}
	}
	ctrl := v.controls
	for id := uintptr(alliedLabel); id <= copyAllied; id++ {
		ctrl[id].visible(!v.updating)
	}
	for id := uintptr(locationLabel); id < placementButton; id++ {
		ctrl[id].visible(v.updating)
	}
	ctrl[placementButton].visible(v.updating || state.Ready)
	hasTarget := v.target() != ""
	playable := state.Ready
	if v.updating {
		playable = hasTarget && v.verified.playable
	}
	matches := state.Update == v.updating && (state.Target == "" || state.Target == v.target() || v.updating && strings.EqualFold(state.Target, v.locationInput))
	intro := v.tr("Choose both original English Red Alert 2 CDs or disc images.", "Kies beide originele Engelstalige cd’s of cd-images van Red Alert 2.")
	heading := v.tr("Install Recomp", "Recomp installeren")
	primary := v.tr("Install", "Installeren")
	ok := state.SourcesAvailable || (v.captured || strings.TrimSpace(ctrl[alliedPath].text()) != "") && strings.TrimSpace(ctrl[sovietPath].text()) != ""
	if v.captured && !state.SourcesAvailable {
		intro = v.tr("Allied CD copied. Choose the Soviet CD.", "Allied-cd ingelezen. Kies de Soviet-cd.")
	}
	if state.SourcesAvailable {
		intro = v.tr("Local Red Alert 2 files are ready for setup.", "De lokale Red Alert 2-bestanden staan klaar voor Setup.")
		primary = v.tr("Build again", "Opnieuw bouwen")
	}
	if v.updating {
		intro = v.tr("Choose your existing Recomp folder.", "Kies de map van je bestaande Recomp-installatie.")
		heading = v.tr("Update Recomp", "Recomp updaten")
		primary = v.tr("Update", "Updaten")
		checking := v.locationChecking || !v.locationDue.IsZero()
		ok = hasTarget && v.verified.conflict == nil && !checking
		if checking {
			primary = v.tr("Checking folder…", "Map controleren…")
		}
		if state.Status == "running" && matches && !state.HDOnly {
			primary = v.tr("Updating…", "Wordt bijgewerkt…")
		}
	}
	if ctrl[titleControl].text() != heading {
		ctrl[titleControl].set(heading)
	}
	if ctrl[introControl].text() != intro {
		ctrl[introControl].set(intro)
	}
	if ctrl[primaryAction].text() != primary {
		ctrl[primaryAction].set(primary)
	}
	for _, def := range wizardControls {
		if def.style&wsTabStop == 0 || def.id == logControl {
			continue
		}
		allowed := true
		switch def.id {
		case alliedPath, alliedFolder, alliedImage, sovietPath, sovietFolder, sovietImage, patchPath, patchBrowse, copyAllied:
			allowed = !state.SourcesAvailable
		case resolutionControl, samplingControl, filterControl, windowControl, displaySave, capturePreset, playButton, hdPrepare, hdOpen:
			allowed = playable
		case primaryAction:
			allowed = ok
		case placementButton, updateMedia:
			allowed = hasTarget
		case fullLog:
			allowed = hasTarget && matches && state.StartedAt != 0 && !state.HDOnly
		}
		ctrl[def.id].enabled(allowed && !busy)
	}
	progress := state.Progress
	measured := matches && state.Status == "running" && progress != nil
	if measured {
		ctrl[progressControl].send(0x406, 0, uintptr(progress.Total))
		ctrl[progressControl].send(0x402, uintptr(progress.Done), 0)
	}
	ctrl[progressControl].visible(measured)
	status := v.message
	if v.updating && !busy && (v.locationChecking || !v.locationDue.IsZero()) {
		status = v.locationStatus()
	}
	if status == "" && matches {
		switch {
		case state.Status == "running":
			elapsed := time.Since(time.Unix(state.StartedAt, 0)).Truncate(time.Second)
			status = state.Caption
			if status == "Installatie afronden" {
				status = v.tr("Finishing setup", status)
			}
			if progress != nil {
				phase := v.tr("Compiling", "Compileren")
				if progress.Kind == "lift" {
					phase = v.tr("Translating game functions", "Spelfuncties omzetten")
				}
				status = fmt.Sprintf("%s %d%%  ·  %d/%d", phase, progress.Percent, progress.Done, progress.Total)
				if remaining := progress.Seconds; remaining > 0 {
					if remaining < 60 {
						status += v.tr("  ·  <1 min left", "  ·  <1 min resterend")
					} else {
						status += fmt.Sprintf("  ·  ~%d min %s", (remaining+30)/60, v.tr("left", "resterend"))
					}
				} else if progress.WaitingSeconds > 0 {
					waited := (time.Duration(progress.WaitingSeconds) * time.Second).String()
					status += fmt.Sprintf(v.tr("  ·  No new progress for %s", "  ·  %s zonder nieuwe voortgang"), waited)
				} else if progress.Done < progress.Total {
					status += v.tr("  ·  Estimating…", "  ·  Resterende tijd bepalen…")
				}
			}
			status += "  ·  " + elapsed.String() + v.tr(" elapsed", " verstreken")
		case state.Status == "error":
			status = state.Error
		case state.HDError != "":
			status = state.HDError
		case state.Status == "done":
			status = v.tr("Finished.", "Afgerond.")
			if state.Backup != "" {
				status += v.tr(" Backup: ", " Back-up: ") + state.Backup
			}
		}
	}
	if status == "" && v.updating {
		status = v.locationStatus()
	}
	if status != v.lastStatus {
		ctrl[statusControl].set(status)
		v.lastStatus = status
	}
	log := ""
	if matches {
		lines := append([]string(nil), state.Log...)
		if state.Error != "" {
			lines = append(lines, state.Error)
		}
		if state.Backup != "" {
			lines = append(lines, v.tr("Backup: ", "Back-up: ")+state.Backup)
		}
		if state.HDOutput != "" {
			lines = append(lines, v.tr("HD artwork: ", "HD-artwork: ")+state.HDOutput)
		}
		log = strings.Join(lines, "\r\n")
	}
	if log != v.lastLog {
		ctrl[logControl].set(log)
		ctrl[logControl].send(0xb1, ^uintptr(0), ^uintptr(0)) // EM_SETSEL
		ctrl[logControl].send(0xb7, 0, 0)                     // EM_SCROLLCARET
		v.lastLog = log
	}
}
