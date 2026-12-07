package main

import (
	"errors"
	"strings"
	"time"
)

func (v *winWizard) openPage(page uintptr) {
	v.page, v.updating = page, page == homeUpdate
	v.message = ""
	v.controls[serialField].set("")
	v.layout()
	if v.updating {
		v.observeLocation(time.Now(), true)
	}
	switch page {
	case 0:
		focusWindow.Call(uintptr(v.controls[homeInstall]))
	case homeSerial, homeUninstall:
		state := v.installer.snapshotState()
		path := state.Preferred
		if path == "" && len(state.Candidates) == 1 {
			path = state.Candidates[0]
		}
		v.controls[maintenancePath].set(path)
		focusWindow.Call(uintptr(v.controls[maintenancePath]))
	case homeMedia:
		focusWindow.Call(uintptr(v.controls[mediaAllied]))
	default:
		focusWindow.Call(uintptr(v.controls[homeBack]))
	}
}

func (v *winWizard) layoutMenu(width, height int) {
	v.heroWidth = 0
	v.move(languageControl, width-145, 12, 120, 144)
	if v.page == 0 {
		rail := max(200, width/4)
		v.heroWidth = width - rail
		for i, id := range []uintptr{homeInstall, homeUpdate, homeSerial, homeMedia, homeUninstall, homeExit} {
			v.move(id, width-rail+17, height-302+i*46, rail-34, 39)
		}
		v.move(statusControl, 25, height-76, v.heroWidth-50, 64)
	} else {
		v.move(titleControl, 25, 16, width-187, 38)
		v.move(homeBack, 25, 62, 187, 29)
		v.move(introControl, 25, 115, width-50, 56)
		v.move(maintenancePath, 25, 182, width-187, 28)
		v.move(maintenanceBrowse, width-153, 182, 128, 28)
		v.move(serialField, 25, 230, width-50, 28)
		v.move(serialSave, 25, 273, 193, 36)
		v.move(uninstallApply, 25, 230, 240, 36)
		v.move(mediaAllied, 25, 182, 210, 36)
		v.move(mediaSoviet, 243, 182, 210, 36)
		v.move(mediaClear, 461, 182, 175, 36)
		v.move(statusControl, 25, 338, width-50, 125)
	}
	invalidate.Call(v.window, 0, 0)
}

func (v *winWizard) refreshMenu(state setupState, busy bool) bool {
	setup := v.page == homeInstall || v.page == homeUpdate
	for _, def := range wizardControls {
		id := def.id
		visible := id == languageControl
		switch {
		case id == modeInstall || id == modeUpdate:
		case id == homeBack:
			visible = v.page != 0
			v.controls[id].enabled(!busy)
		case id >= homeInstall && id <= homeExit:
			visible = v.page == 0
			v.controls[id].enabled(!busy)
		case id >= maintenancePath:
			switch id {
			case maintenancePath, maintenanceBrowse:
				visible = v.page == homeSerial || v.page == homeUninstall
			case serialField, serialSave:
				visible = v.page == homeSerial
			case mediaAllied, mediaSoviet, mediaClear:
				visible = v.page == homeMedia
			case uninstallApply:
				visible = v.page == homeUninstall
			}
			v.controls[id].enabled(!busy)
		case id == titleControl || id == introControl:
			visible = v.page != 0
		case id == statusControl:
			visible = v.page != 0 || v.message != ""
		case setup:
			if id >= alliedLabel && id < placementButton || id == progressControl {
				continue // the setup page controls these
			}
			visible = true
		}
		v.controls[id].visible(visible)
	}
	if setup {
		return false
	}
	var title, intro string
	status := v.message
	switch v.page {
	case homeSerial:
		title = v.tr("Assign serial key", "Serienummer toewijzen")
		intro = v.tr("Select a Recomp installation and enter your own Red Alert 2 serial key.", "Kies een Recomp-installatie en vul je eigen Red Alert 2-serienummer in.")
	case homeMedia:
		title = v.tr("Bind CD image", "Cd-image koppelen")
		intro = v.tr("Remember the Allied and Soviet images for the Install page.", "Onthoud de Allied- en Soviet-images voor de installatie.")
		if status == "" {
			status = "Allied: " + state.Discs[0] + "\r\nSoviet: " + state.Discs[1]
		}
	case homeUninstall:
		title = v.tr("Uninstall", "Verwijderen")
		intro = v.tr("Close the game. Select the Recomp folder to move it, including saves and mods, to a recovery folder.", "Sluit het spel. Kies de Recomp-map die je met saves en mods naar een herstelmap wilt verplaatsen.")
	}
	for id, value := range map[uintptr]string{titleControl: title, introControl: intro, statusControl: status} {
		if v.controls[id].text() != value {
			v.controls[id].set(value)
		}
	}
	v.lastStatus = ""
	return true
}

func (v *winWizard) bindImage(soviet bool) {
	v.pickingMedia = true
	path, err := pickWindowsMedia(v.window, "image", !v.dutch)
	v.pickingMedia = false
	if err != nil {
		if !errors.Is(err, errCancelled) {
			v.message = err.Error()
		}
		return
	}
	slot := 0
	if soviet {
		slot = 1
	}
	v.saveDiscBinding(slot, path)
}

func (v *winWizard) saveDiscBinding(slot int, path string) {
	v.async(func() func() {
		paths, err := v.installer.bindDisc(slot, path)
		return func() {
			v.message = ""
			if err != nil {
				v.message = err.Error()
				return
			}
			v.captured = false
			for i, id := range []uintptr{alliedPath, sovietPath} {
				v.controls[id].set(paths[i])
			}
		}
	})
}

func (v *winWizard) confirmUninstall() {
	root, err := selectedRoot(strings.TrimSpace(v.controls[maintenancePath].text()))
	if err != nil {
		v.message = err.Error()
		return
	}
	v.pickingMedia = true
	answer := v.alert(v.tr("Move this entire Recomp installation to a recovery folder?", "Deze Recomp-installatie volledig naar een herstelmap verplaatsen?")+"\n\n"+root, 0x124)
	v.pickingMedia = false
	if answer != 6 {
		return
	}
	v.async(func() func() {
		result, err := v.installer.uninstall(root)
		return func() {
			if err != nil {
				v.message = err.Error()
				return
			}
			state := v.installer.snapshotState()
			preferred := state.Preferred
			if preferred == "" && len(state.Candidates) > 0 {
				preferred = state.Candidates[0]
			}
			v.controls[location].send(0x14b, 0, 0) // CB_RESETCONTENT
			if preferred != "" {
				v.controls[location].addOption(preferred)
			}
			for _, candidate := range state.Candidates {
				if !strings.EqualFold(candidate, preferred) {
					v.controls[location].addOption(candidate)
				}
			}
			v.setLocationText(preferred)
			v.controls[maintenancePath].set("")
			v.message = v.tr("Installation moved to ", "Installatie verplaatst naar ") + result.Backup
			if result.Warning != "" {
				v.message += "\r\n" + v.tr("A shortcut could not be removed.", result.Warning)
			}
		}
	})
}
