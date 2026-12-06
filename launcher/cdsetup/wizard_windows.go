package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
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
	checkLocation
	resolutionLabel
	resolutionControl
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
)

type winWizard struct {
	installer                           *installer
	instance, window, font, headingFont uintptr
	dpi                                 int
	dutch, updating, pending, captured  bool
	complete                            chan func()
	controls                            map[uintptr]winControl
	verified                            map[string]any
	lastStatus, lastLog                 string
	message                             string
	lastJob                             int64
	appliedJob                          bool
}

type controlDef struct {
	id             uintptr
	class          string
	english, dutch string
	style, exStyle uintptr
}

var wizardControls = []controlDef{
	{titleControl, "STATIC", "Red Alert 2 Recomp", "Red Alert 2 Recomp", 0, 0},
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
	{checkLocation, "BUTTON", "Check folder", "Map controleren", wsTabStop, 0},
	{resolutionLabel, "STATIC", "Battlefield resolution", "Slagveldresolutie", 0, 0},
	{resolutionControl, "COMBOBOX", "", "", wsTabStop | wsVScroll | 3, 0},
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
		handle, _, err := createWindow.Call(def.exStyle, uintptr(unsafe.Pointer(wide(def.class))), uintptr(unsafe.Pointer(wide(v.tr(def.english, def.dutch)))),
			wsChild|wsVisible|def.style, 0, 0, 0, 0, v.window, def.id, v.instance, 0)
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
	}
	v.fill(languageControl, []string{"English", "Nederlands"})
	if v.dutch {
		v.controls[languageControl].send(cbSetCurSel, 1, 0)
	}
	state := v.installer.snapshotState()
	for _, path := range state.Candidates {
		v.controls[location].addOption(path)
	}
	preferred := state.Preferred
	if preferred == "" && len(state.Candidates) > 0 {
		preferred = state.Candidates[0]
	}
	v.controls[location].set(preferred)
	v.localize()
	return nil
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

var resolutions = []string{"", "auto", "800x600", "1280x720", "1920x1080", "2560x1080", "2560x1440", "3440x1440", "3840x2160"}
var filters = []string{"", "sharp", "smooth", "nearest", "integer", "crt"}
var windowModes = []string{"", "0", "1"}
var methods = []string{"auto", "cpu", "learned", "vulkan", "off"}

func (v *winWizard) localize() {
	for _, def := range wizardControls {
		if def.english != "" && def.id != titleControl {
			v.controls[def.id].set(v.tr(def.english, def.dutch))
		}
	}
	keep := v.tr("Keep current", "Huidige behouden")
	v.fill(resolutionControl, append([]string{keep, v.tr("Automatic", "Automatisch")}, resolutions[2:]...))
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
	margin, row := 20, width-40
	v.move(titleControl, margin, 15, row-130, 34)
	v.move(languageControl, width-140, 17, 120, 165)
	v.move(modeInstall, margin, 49, 116, 24)
	v.move(modeUpdate, margin+132, 49, 116, 24)
	v.move(introControl, margin, 78, row, 19)
	for i, line := range [][4]uintptr{{alliedLabel, alliedPath, alliedFolder, alliedImage}, {sovietLabel, sovietPath, sovietFolder, sovietImage}, {patchLabel, patchPath, 0, patchBrowse}, {locationLabel, location, chooseLocation, checkLocation}} {
		y := 105 + i*47
		if i == 3 {
			y = 105
		}
		v.move(line[0], margin, y, row, 18)
		editHeight := 24
		if i == 3 {
			editHeight = 190
		}
		two := line[2] != 0
		fieldWidth := row - 132
		if two {
			fieldWidth -= 120
		}
		v.move(line[1], margin, y+18, fieldWidth, editHeight)
		if two {
			v.move(line[2], width-260, y+18, 110, 24)
		}
		v.move(line[3], width-145, y+18, 125, 24)
	}
	v.move(copyAllied, margin, 245, 268, 25)
	for i, line := range [][2]uintptr{{resolutionLabel, resolutionControl}, {filterLabel, filterControl}, {windowLabel, windowControl}} {
		col := row / 3
		v.move(line[0], margin+i*col, 163, col-8, 20)
		v.move(line[1], margin+i*col, 183, col-8, 230)
	}
	v.move(displaySave, margin, 220, 204, 26)
	v.move(capturePreset, margin+213, 220, 186, 26)
	if v.updating {
		v.move(placementButton, margin+408, 220, row-408, 26)
	} else {
		v.move(placementButton, width-269, 245, 249, 25)
	}
	v.move(hdLabel, margin, 283, 138, 20)
	v.move(hdMethod, margin+140, 279, row-140, 175)
	v.move(hdSourceLabel, margin, 316, row, 18)
	v.move(hdSource, margin, 333, row-130, 24)
	v.move(hdBrowse, width-141, 333, 121, 24)
	v.move(hdTerrain, margin, 365, 136, 23)
	v.move(hdMenu, margin+143, 365, 120, 23)
	v.move(hdPrepare, width-314, 364, 151, 25)
	v.move(hdOpen, width-155, 364, 135, 25)
	v.move(primaryAction, margin, 401, 138, 28)
	v.move(playButton, margin+148, 401, 107, 28)
	v.move(fullLog, margin+265, 401, 148, 28)
	v.move(closeButton, width-123, 401, 103, 28)
	v.move(statusControl, margin, 438, row, 20)
	v.move(progressControl, margin, 463, row, 15)
	v.move(logControl, margin, 488, row, max(62, height-508))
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
	path, err := pickWindowsMedia(v.window, kind, !v.dutch)
	v.message = ""
	if err == nil {
		v.controls[field].set(path)
		if field == location {
			v.verified = nil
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
		root, _ := v.verified["path"].(string)
		return root
	}
	return v.installer.root
}
func (v *winWizard) displayOptions(path string, preset bool) updateRequest {
	if preset {
		return updateRequest{Path: path, Resolution: "1280x720", Window: "0", External: true}
	}
	return updateRequest{Path: path, Resolution: v.selection(resolutionControl, resolutions),
		Scale: v.selection(filterControl, filters), Window: v.selection(windowControl, windowModes)}
}
func (v *winWizard) check(path string) {
	v.verified = nil
	v.async(func() func() {
		result, _, err := v.installer.update(updateRequest{Path: path}, "api/location")
		return func() {
			if err != nil {
				v.message = err.Error()
				return
			}
			info := result.(map[string]any)
			v.controls[location].set(info["path"].(string))
			v.verified = info
			switch {
			case v.verified["conflict"] != nil:
				v.message = fmt.Sprint(v.verified["conflict"])
			case v.verified["count"].(int) == 0:
				v.message = v.tr("Source files are up to date. You can rebuild.", "Bronbestanden zijn actueel. Je kunt opnieuw bouwen.")
			default:
				v.message = v.tr("Installation verified. Ready to update.", "Installatie gecontroleerd. Je kunt updaten.")
			}
			focusWindow.Call(uintptr(v.controls[primaryAction]))
		}
	})
}

func (v *winWizard) managePlacement(path string) {
	v.async(func() func() {
		plan, err := inspectPlacement(path)
		return func() {
			v.message = ""
			if err != nil && (plan == nil || plan.Destination == "") {
				v.message = err.Error()
				return
			}
			choice := placementRequest{Path: path}
			if plan.Destination != "" {
				if plan.Existing {
					if v.alert(v.tr("Select the existing installation in Programs?", "De bestaande installatie in Programma's selecteren?")+"\n"+plan.Destination, 0x24) == 6 {
						v.updating = true
						v.layout()
						v.controls[location].set(plan.Destination)
						v.check(plan.Destination)
						return
					}
				} else {
					choice.Relocate = v.alert(v.tr("Copy the installation to Programs?", "De installatie naar Programma's kopiëren?")+"\n"+plan.Destination, 0x24) == 6
				}
			}
			if plan.Desktop || choice.Relocate {
				choice.Desktop = v.alert(v.tr("Create a desktop shortcut?", "Een bureaubladsnelkoppeling maken?"), 0x24) == 6
			}
			if plan.Menu || choice.Relocate {
				choice.Menu = v.alert(v.tr("Create a Start menu shortcut?", "Een snelkoppeling in het Startmenu maken?"), 0x24) == 6
			}
			if !choice.Relocate && !choice.Desktop && !choice.Menu {
				v.message = v.tr("The installation folder and shortcuts are ready.", "De programmamap en snelkoppelingen staan klaar.")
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
						v.updating = true
						v.layout()
						v.controls[location].set(result["path"])
						v.check(result["path"])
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

func (v *winWizard) command(id uintptr) {
	if id == location {
		v.verified = nil
		v.message = ""
		return
	}
	if v.pending || v.installer.snapshotState().Status == "running" {
		return
	}
	if c := v.controls[id]; c == 0 {
		return
	}
	ctrl := v.controls
	path := v.target()
	switch id {
	case modeInstall, modeUpdate:
		v.updating = id == modeUpdate
		v.layout()
		v.message = ""
	case languageControl:
		v.dutch = ctrl[id].send(cbGetCurSel, 0, 0) == 1
		v.localize()
	case closeButton:
		destroyWindow.Call(v.window)
		return
	case alliedFolder:
		v.browse("folder", alliedPath)
	case alliedImage:
		v.browse("image", alliedPath)
	case sovietFolder:
		v.browse("folder", sovietPath)
	case sovietImage:
		v.browse("image", sovietPath)
	case patchBrowse:
		v.browse("patch", patchPath)
	case hdBrowse:
		v.browse("hd-source", hdSource)
	case chooseLocation:
		v.browse("installation", location)
	case checkLocation:
		v.check(strings.TrimSpace(ctrl[location].text()))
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
			v.managePlacement(path)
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
			if path == "" || v.verified["conflict"] != nil {
				return
			}
			v.perform(func() error {
				_, _, err := v.installer.update(updateRequest{Path: path, hdRequest: opts}, "api/update")
				return err
			}, "")
		} else {
			q := installRequest{Discs: [2]string{strings.TrimSpace(ctrl[alliedPath].text()), strings.TrimSpace(ctrl[sovietPath].text())},
				Reuse: v.installer.snapshotState().SourcesAvailable, UseSnapshot: v.captured, Patch: strings.TrimSpace(ctrl[patchPath].text()), hdRequest: opts}
			v.perform(func() error { return v.installer.install(q) }, "")
		}
	}
	v.refresh()
}

func (v *winWizard) refresh() {
	if v.controls[logControl] == 0 {
		return
	}
	state := v.installer.snapshotState()
	if state.StartedAt != v.lastJob {
		v.lastJob, v.appliedJob = state.StartedAt, false
	}
	if state.Status == "done" && !v.appliedJob {
		v.appliedJob = true
		if v.verified != nil && state.Update && !state.HDOnly && v.target() == state.Target {
			v.verified["playable"] = true
		}
	}
	ctrl := v.controls
	for _, id := range []uintptr{modeInstall, modeUpdate} {
		selected := id == modeUpdate == v.updating
		if ctrl[id].checked() != selected {
			value := uintptr(0)
			if selected {
				value = 1
			}
			ctrl[id].send(bmSetCheck, value, 0)
		}
	}
	for id := uintptr(alliedLabel); id <= copyAllied; id++ {
		ctrl[id].visible(!v.updating)
	}
	for id := uintptr(locationLabel); id < placementButton; id++ {
		ctrl[id].visible(v.updating)
	}
	ctrl[placementButton].visible(v.updating || state.Ready)
	busy := v.pending || state.Status == "running"
	hasTarget := v.target() != ""
	playable := state.Ready
	if v.updating {
		playable, _ = v.verified["playable"].(bool)
	}
	matches := state.Update == v.updating && (state.Target == "" || state.Target == v.target())
	intro := v.tr("Choose both original English Red Alert 2 CDs or disc images.", "Kies beide originele Engelstalige cd’s of cd-images van Red Alert 2.")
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
		intro = v.tr("Select the Recomp folder, then check it before updating.", "Selecteer de Recomp-map en controleer die voordat je updatet.")
		primary = v.tr("Update", "Updaten")
		ok = hasTarget && v.verified["conflict"] == nil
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
		case resolutionControl, filterControl, windowControl, displaySave, capturePreset, playButton, hdPrepare, hdOpen:
			allowed = playable
		case primaryAction:
			allowed = ok
		case placementButton:
			allowed = hasTarget
		case fullLog:
			allowed = hasTarget && matches && state.StartedAt != 0 && !state.HDOnly
		}
		ctrl[def.id].enabled(allowed && !busy)
	}
	if matches && state.Total > 0 {
		ctrl[progressControl].send(0x406, 0, uintptr(state.Total)) // PBM_SETRANGE32
		ctrl[progressControl].send(0x402, uintptr(state.Step), 0)  // PBM_SETPOS
	} else {
		ctrl[progressControl].send(0x402, 0, 0)
	}
	ctrl[progressControl].visible(matches && state.Status == "running" && state.Total > 0)
	status := v.message
	if status == "" && matches {
		switch {
		case state.Status == "running":
			elapsed := time.Since(time.Unix(state.StartedAt, 0)).Truncate(time.Second)
			status = fmt.Sprintf("%s  ·  %s", state.Caption, elapsed)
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
