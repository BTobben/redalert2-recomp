package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
)

type change struct {
	path          string
	before, after []byte
	mode          os.FileMode
	exists        bool
}

func readChange(root, name string) (change, error) {
	c := change{path: filepath.Join(root, name), mode: 0644}
	// Windows can expand an 8.3 alias or restore the case of the root path.
	// Canonicalize that root before checking for redirected child folders.
	canonicalRoot, err := filepath.EvalSymlinks(root)
	if err != nil {
		return c, err
	}
	expectedParent := filepath.Dir(filepath.Join(canonicalRoot, name))
	parent, err := filepath.EvalSymlinks(expectedParent)
	if err != nil {
		return c, err
	}
	if parent != expectedParent && (runtime.GOOS != "windows" || !strings.EqualFold(parent, expectedParent)) {
		return c, fmt.Errorf("Linked folder: %s", name)
	}
	info, err := os.Lstat(c.path)
	if errors.Is(err, os.ErrNotExist) {
		return c, nil
	}
	if err != nil {
		return c, err
	}
	if !info.Mode().IsRegular() || info.Size() > 8<<20 {
		return c, fmt.Errorf("Unexpected file: %s", name)
	}
	c.exists = true
	c.mode = info.Mode().Perm()
	c.before, err = os.ReadFile(c.path)
	return c, err
}

func sourceHash(b []byte) string {
	return fmt.Sprintf("%x", sha256.Sum256(bytes.ReplaceAll(b, []byte("\r\n"), []byte("\n"))))
}

func sourceChanges(bundle, root string) ([]change, error) {
	var changes []change
	for _, f := range updateFiles {
		c, err := readChange(root, f.path)
		if err != nil {
			return nil, err
		}
		previous := sourceHash(c.before)
		if previous == f.release {
			continue
		}
		compatible := !c.exists && f.base == ""
		if c.exists {
			compatible = previous == f.base
			for _, known := range previousSources[f.path] {
				compatible = compatible || previous == known
			}
		}
		if !compatible {
			return nil, fmt.Errorf("Versieconflict in %s", f.path)
		}
		c.after, err = os.ReadFile(filepath.Join(bundle, f.path))
		if err != nil || sourceHash(c.after) != f.release {
			return nil, fmt.Errorf("Onvolledig installatiepakket: %s", f.path)
		}
		changes = append(changes, c)
	}
	return changes, nil
}

func replaceFile(path string, data []byte, mode os.FileMode) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".ra2-update-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	if _, err = f.Write(data); err == nil {
		err = f.Chmod(mode)
	}
	err = errors.Join(err, f.Close())
	if err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}

// Keep the original contents in a per-operation backup before changing any file.
func applyChanges(root string, changes []change) (string, error) {
	return applyChangesWithBackup(root, "", changes)
}

func applyChangesWithBackup(root, backup string, changes []change) (string, error) {
	if len(changes) == 0 {
		return backup, nil
	}
	if backup == "" {
		var err error
		backup, err = os.MkdirTemp(root, "recomp-backup-")
		if err != nil {
			return "", err
		}
	}

	for _, c := range changes {
		if !c.exists {
			continue
		}
		name, err := filepath.Rel(root, c.path)
		if err != nil {
			return backup, err
		}
		dest := filepath.Join(backup, name)
		if err = os.MkdirAll(filepath.Dir(dest), 0700); err != nil {
			return backup, err
		}
		if err = os.WriteFile(dest, c.before, c.mode); err != nil {
			return backup, err
		}
	}
	for i, c := range changes {
		if err := replaceFile(c.path, c.after, c.mode); err != nil {
			for j := i - 1; j >= 0; j-- {
				old := changes[j]
				if old.exists {
					err = errors.Join(err, replaceFile(old.path, old.before, old.mode))
				} else {
					err = errors.Join(err, os.Remove(old.path))
				}
			}
			return backup, fmt.Errorf("%w (backup: %s)", err, backup)
		}
	}
	return backup, nil
}

// Preserve unrelated settings, legacy single-byte text, comments and line endings.
func setINI(b []byte, section, key, value string) []byte {
	eol := "\n"
	if bytes.Contains(b, []byte("\r\n")) {
		eol = "\r\n"
	}
	text := strings.TrimPrefix(string(b), "\xef\xbb\xbf")
	bom := string(b[:len(b)-len(text)])
	lines := strings.Split(strings.TrimSuffix(text, eol), eol)
	if len(text) == 0 {
		lines = nil
	}
	active, found := false, false
	insert := -1
	for i, line := range lines {
		trimmed := strings.TrimSpace(line)
		if strings.HasPrefix(trimmed, "[") && strings.HasSuffix(trimmed, "]") {
			active = strings.EqualFold(trimmed, "["+section+"]")
			if active {
				insert = i + 1
			}
		} else if active {
			insert = i + 1
			k, _, ok := strings.Cut(trimmed, "=")
			if ok && strings.EqualFold(strings.TrimSpace(k), key) {
				lines[i] = key + "=" + value
				found = true
			}
		}
	}
	if !found {
		entry := key + "=" + value
		if insert < 0 {
			lines = append(lines, "["+section+"]", entry)
		} else {
			lines = append(lines, "")
			copy(lines[insert+1:], lines[insert:])
			lines[insert] = entry
		}
	}
	return []byte(bom + strings.Join(lines, eol) + eol)
}

func selectedRoot(path string) (string, error) {
	if !filepath.IsAbs(path) {
		return "", errors.New("Vul een volledig pad naar de installatiemap in.")
	}
	root := filepath.Clean(path)
	if strings.EqualFold(filepath.Base(root), "game") && regularFile(filepath.Join(root, "game.exe")) {
		root = filepath.Dir(root)
	}
	root, err := filepath.EvalSymlinks(root)
	if err != nil || !regularFile(filepath.Join(root, "run_lift.py")) || !regularFile(filepath.Join(root, "game", "game.exe")) {
		return "", errors.New("Hier is geen Recomp-installatie met game/game.exe gevonden.")
	}
	return root, nil
}

func hostPath(root string) string {
	if runtime.GOOS == "linux" && !regularFile(filepath.Join(root, gameExecutable)) && regularFile(filepath.Join(root, "build-linux-game", "ra2")) {
		return filepath.Join(root, "build-linux-game", "ra2")
	}
	return filepath.Join(root, gameExecutable)
}

// Both hosts use sharp when the presenter has no saved filter.
func activeScale(root string) string {
	name := filepath.Join(filepath.Base(filepath.Dir(hostPath(root))), "ra2.ini")
	c, err := readChange(root, name)
	if err != nil {
		return "sharp"
	}
	active := false
	scale := "sharp"
	for _, line := range strings.Split(strings.TrimPrefix(string(c.before), "\ufeff"), "\n") {
		line = strings.TrimSpace(line)
		if strings.HasPrefix(line, "[") {
			active = strings.EqualFold(line, "[present]")
		} else if key, val, ok := strings.Cut(line, "="); active && ok && strings.EqualFold(strings.TrimSpace(key), "scale") {
			switch v := strings.ToLower(strings.TrimSpace(val)); v {
			case "sharp", "smooth", "nearest", "integer", "crt":
				scale = v
			}
		}
	}
	return scale
}

// Keep the game and both setup frontends in sync with src/runtime/resolutions.h.
var resolutions = []string{
	"", "auto", "native", "800x600", "1024x768", "1200x800", "1280x720", "1280x800", "1366x768",
	"1440x900", "1440x960", "1600x900", "1620x1080", "1680x1050", "1720x720", "1920x1080", "1920x1200",
	"1920x1280", "2256x1504", "2560x1080", "2560x1440", "2560x1600", "2736x1824", "3440x1440", "3840x1600", "3840x2160",
}

var samplingLevels = []string{"", "1", "2", "4", "8"}

type updateRequest struct {
	Path, Resolution, Scale, Window string
	Supersampling                   string
	hdRequest
	External      bool
	Placement     buildPlacement
	ShortcutsOnly bool
}

func validateDisplayOptions(q updateRequest) error {
	if q.External && (runtime.GOOS != "windows" || q.Window != "0" || q.Resolution != "1280x720") {
		return errors.New("Invalid Windows capture preset")
	}
	if !slices.Contains(resolutions, q.Resolution) && q.Resolution != "supersample" {
		return errors.New("Unknown resolution")
	}
	if !slices.Contains(samplingLevels, q.Supersampling) {
		return errors.New("Unknown supersampling level")
	}
	switch q.Scale {
	case "", "sharp", "smooth", "nearest", "integer", "crt":
	default:
		return errors.New("Unknown filter")
	}
	if q.Window != "" && q.Window != "0" && q.Window != "1" {
		return errors.New("Unknown window mode")
	}
	return nil
}

func displayChanges(root string, q updateRequest) ([]change, error) {
	if err := validateDisplayOptions(q); err != nil {
		return nil, err
	}
	var changes []change
	if q.Resolution != "" || runtime.GOOS == "windows" {
		game := filepath.Join(root, "game")
		entries, err := os.ReadDir(game)
		if err != nil {
			return nil, err
		}
		file := "ra2.ini"
		for _, e := range entries {
			if strings.EqualFold(e.Name(), file) {
				file = e.Name()
				break
			}
		}
		actualGame, err := filepath.EvalSymlinks(game)
		if err != nil {
			return nil, err
		}
		c, err := readChange(actualGame, file)
		// Keep backups under the selected Recomp root even when setup linked game/.
		c.path = filepath.Join(game, file)
		if err != nil {
			return nil, err
		}
		if bytes.IndexByte(c.before, 0) >= 0 {
			return nil, errors.New("Dit INI-bestand heeft een niet-ondersteunde tekstcodering.")
		}
		c.after = setINI(c.before, "Video", "AllowHiResModes", "yes")
		switch q.Resolution {
		case "":
		case "auto", "native", "supersample":
			c.after = setINI(c.after, "Video", "RecompAutoSize", q.Resolution)
		default:
			w, h, _ := strings.Cut(q.Resolution, "x")
			c.after = setINI(c.after, "Video", "ScreenWidth", w)
			c.after = setINI(c.after, "Video", "ScreenHeight", h)
			c.after = setINI(c.after, "Video", "RecompAutoSize", "manual")
		}
		if !bytes.Equal(c.after, c.before) {
			changes = append(changes, c)
		}
	}
	if q.Scale != "" || q.Window != "" || q.Supersampling != "" {
		host := hostPath(root)
		if !regularFile(host) {
			return nil, errors.New("Bouw Recomp eerst om de beeldmodus te kiezen.")
		}
		c, err := readChange(root, filepath.Join(filepath.Base(filepath.Dir(host)), "ra2.ini"))
		if err != nil {
			return nil, err
		}
		if bytes.IndexByte(c.before, 0) >= 0 {
			return nil, errors.New("Dit INI-bestand heeft een niet-ondersteunde tekstcodering.")
		}
		c.after = c.before
		if q.Scale != "" {
			c.after = setINI(c.after, "present", "scale", q.Scale)
		}
		if q.Supersampling != "" {
			c.after = setINI(c.after, "present", "supersampling", q.Supersampling)
		}
		if q.Window != "" {
			c.after = setINI(c.after, "present", "fullscreen", q.Window)
			if q.External {
				c.after = setINI(c.after, "present", "window", "center720")
			}
		}
		if !bytes.Equal(c.after, c.before) {
			changes = append(changes, c)
		}
	}
	return changes, nil
}

func (a *installer) updateAPI(w http.ResponseWriter, r *http.Request, action string) {
	var q updateRequest
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&q); err != nil {
		reject(w, 400, "Invalid request")
		return
	}
	result, status, err := a.update(q, action)
	replyAction(w, status, result, err)
}

type updateLocationInfo struct {
	path     string
	playable bool
	count    int
	conflict error
}

func (a *installer) updateLocation(root string) updateLocationInfo {
	plan, conflict := sourceChanges(a.root, root)
	return updateLocationInfo{path: root, playable: regularFile(hostPath(root)), count: len(plan), conflict: conflict}
}

func (a *installer) update(q updateRequest, action string) (any, int, error) {
	root, err := selectedRoot(q.Path)
	if err != nil {
		return nil, 0, setupError{400, err.Error()}
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" {
		return nil, 0, setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	if action == "api/location" {
		location := a.updateLocation(root)
		result := map[string]any{"path": location.path, "playable": location.playable, "count": location.count, "yuri": regularFile(filepath.Join(root, "game", "gamemd.exe")) && regularFile(filepath.Join(root, "game", "ra2md.mix"))}
		result["scale"] = activeScale(root)
		if runtime.GOOS == "windows" {
			result["windowsHost"] = hostPath(root)
		}
		if actual, err := filepath.EvalSymlinks(filepath.Join(root, "game")); err == nil && actual != filepath.Join(root, "game") {
			result["linkedGame"] = actual
		}
		options, placementErr := inspectPlacement(root, a.state.linkSource(root), true)
		if placementErr != nil {
			result["placementError"] = placementErr.Error()
		}
		if options != nil {
			result["placement"] = options
			if q.ShortcutsOnly {
				shortcuts := options
				if options.Destination != "" {
					shortcuts, placementErr = inspectPlacement(root, a.state.linkSource(root), false)
				}
				if placementErr != nil {
					result["placementError"] = placementErr.Error()
				} else {
					result["shortcuts"] = shortcuts
				}
			}
		}
		if location.conflict != nil {
			result["conflict"] = location.conflict.Error()
		}
		return result, http.StatusOK, nil
	}
	if action == "api/display" {
		release, err := reserveBuild(root)
		if err != nil {
			return nil, 0, setupError{409, err.Error()}
		}
		defer release()
		plan, err := displayChanges(root, q)
		if err != nil {
			return nil, 0, setupError{400, err.Error()}
		}
		backup, err := applyChanges(root, plan)
		if err != nil {
			return nil, 0, setupError{500, err.Error()}
		}
		return map[string]string{"backup": backup}, http.StatusOK, nil
	}
	if err := validateDisplayOptions(q); err != nil {
		return nil, 0, setupError{400, err.Error()}
	}
	hd, err := q.hdRequest.checked()
	if err != nil {
		return nil, 0, setupError{400, err.Error()}
	}
	source := root
	root, release, err := a.reserveBuildFolder(source, q.Placement)
	if err != nil {
		return nil, 0, setupError{409, err.Error()}
	}
	a.beginBuild(root, nil, "", release, true, a.prepareUpdate(root), hd, &q)
	if q.Placement == copyThenBuild {
		a.state.copiedFrom = source
	}
	state := a.state
	state.Log = append([]string(nil), state.Log...)
	return state, http.StatusAccepted, nil
}

func (a *installer) prepareUpdate(root string) func() (string, error) {
	return func() (string, error) {
		plan, err := sourceChanges(a.root, root)
		if err != nil {
			return "", err
		}
		return applyChanges(root, plan)
	}
}
