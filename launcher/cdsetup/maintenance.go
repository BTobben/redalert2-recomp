package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
)

const discBindingsFile = ".recomp-disc-images.json"

func discBindings(root string) (paths [2]string) {
	if file, err := readChange(root, discBindingsFile); err == nil && file.exists {
		_ = json.Unmarshal(file.before, &paths)
	}
	return paths
}

func (a *installer) bindDisc(slot int, path string) ([2]string, error) {
	a.mu.Lock()
	defer a.mu.Unlock()
	paths := discBindings(a.root)
	if a.closing || a.picking || a.state.Status == "running" {
		return paths, setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	if slot < -1 || slot >= len(paths) || (slot == -1 && path != "") {
		return paths, setupError{400, "Kies Allied of Soviet."}
	}
	if path != "" {
		var err error
		path, err = validateMedia(path)
		if err != nil || !regularFile(path) {
			return paths, setupError{400, "Kies een leesbaar ISO-, MDF- of MDS-bestand."}
		}
		path = filepath.Clean(path)
		other := paths[1-slot]
		if strings.EqualFold(path, other) {
			return paths, setupError{400, "Kies voor elke cd een eigen bron."}
		}
	}
	file, err := readChange(a.root, discBindingsFile)
	if err != nil {
		return paths, err
	}
	if slot == -1 {
		paths = [2]string{}
	} else {
		paths[slot] = path
	}
	data, err := json.Marshal(paths)
	if err != nil {
		return paths, err
	}
	if err = replaceFile(file.path, data, 0600); err == nil {
		a.state.Discs = paths
	}
	return paths, err
}

func (a *installer) addBoundMedia(path string) error {
	root, err := selectedRoot(path)
	if err != nil {
		return setupError{400, err.Error()}
	}
	a.mu.Lock()
	if a.closing || a.picking || a.state.Status == "running" {
		a.mu.Unlock()
		return setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	paths := discBindings(a.root)
	if !regularFile(paths[0]) || !regularFile(paths[1]) {
		a.mu.Unlock()
		return setupError{400, "Kies twee bereikbare cd-images, één voor Allied en één voor Soviet."}
	}
	a.picking = true
	a.mu.Unlock()
	defer func() { a.mu.Lock(); a.picking = false; a.mu.Unlock() }()

	release, err := reserveBuild(root)
	if err != nil {
		return setupError{409, err.Error()}
	}
	defer release()
	args := []string{filepath.Join(a.root, "tools", "cd_install.py"), "--add-media",
		"--cd1", paths[0], "--cd2", paths[1], "--output", filepath.Join(root, "game")}
	python := []string{"python3"}
	if runtime.GOOS == "windows" {
		python = []string{"py", "python", "python3"}
	}
	for _, name := range python {
		var options []string
		if name == "py" {
			options = []string{"-3"}
		}
		probe := exec.Command(name, append(options, "--version")...)
		configureHDEngine(probe)
		version, err := probe.CombinedOutput()
		if err != nil || !strings.HasPrefix(string(version), "Python 3.") {
			continue
		}
		cmd := exec.Command(name, append(options, args...)...)
		cmd.Dir = root
		configureHDEngine(cmd)
		if output, err := cmd.CombinedOutput(); err != nil {
			details := strings.TrimSpace(string(output))
			if i := strings.LastIndex(details, "CD setup failed: "); i >= 0 {
				details = details[i:]
			}
			return fmt.Errorf("Cd-bestanden toevoegen mislukt. %s", details)
		}
		a.mu.Lock()
		a.state.SourcesAvailable = a.sourcesAvailable()
		a.state.Ready = a.canPlay()
		a.mu.Unlock()
		return nil
	}
	return errors.New("Installeer Python 3 om de cd-bestanden aan de installatie toe te voegen.")
}

// A serial belongs to this copy of the game. Keep it out of global registry,
// command-line arguments and installer logs.
func (a *installer) assignSerial(root, input string) error {
	serial := strings.NewReplacer("-", "", " ", "").Replace(strings.TrimSpace(input))
	if len(serial) < 10 || len(serial) > 32 || strings.IndexFunc(serial, func(r rune) bool { return r < '0' || r > '9' }) >= 0 {
		return setupError{400, "Vul je eigen numerieke Red Alert 2-serienummer in."}
	}
	root, err := selectedRoot(root)
	if err != nil {
		return setupError{400, err.Error()}
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" {
		return setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	release, err := reserveBuild(root)
	if err != nil {
		return setupError{409, err.Error()}
	}
	defer release()
	file, err := readChange(root, "game/.recomp-ra2.reg")
	if err != nil {
		return err
	}
	data := []byte("REGEDIT4\n\n[HKEY_LOCAL_MACHINE\\Software\\Westwood\\Red Alert 2]\n\"Serial\"=\"" + serial + "\"\n")
	return replaceFile(file.path, data, 0600)
}

// Keep the entire folder recoverable, even when it contains locally imported
// game data, saves, mods or build files that need to stay together.
type uninstallResult struct {
	Backup  string `json:"backup"`
	Warning string `json:"warning,omitempty"`
}

func (a *installer) uninstall(path string) (uninstallResult, error) {
	root, err := selectedRoot(path)
	if err != nil {
		return uninstallResult{}, setupError{400, err.Error()}
	}
	if _, err := os.Lstat(filepath.Join(root, ".git")); !errors.Is(err, fs.ErrNotExist) ||
		filepath.Dir(root) == root || below(root, a.root) {
		return uninstallResult{}, setupError{400, "Kies de map van een uitgepakte Recomp-installatie."}
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" {
		return uninstallResult{}, setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	release, err := reserveBuild(root)
	if err != nil {
		return uninstallResult{}, setupError{409, err.Error()}
	}
	defer release()
	backupDir, err := os.MkdirTemp(filepath.Dir(root), "RA2-removed-")
	if err != nil {
		return uninstallResult{}, err
	}
	backup := filepath.Join(backupDir, filepath.Base(root))
	if err = moveForUninstall(root, backup); err != nil {
		_ = os.Remove(backupDir)
		return uninstallResult{}, err
	}

	discs := a.state.Discs
	a.state = setupState{
		Root: a.root, Status: "idle", Log: []string{},
		Preferred: preferredInstall(), Candidates: installCandidates(a.root),
		Discs: discs, Ready: a.canPlay(), SourcesAvailable: a.sourcesAvailable(),
	}
	result := uninstallResult{Backup: backup}
	if err := removeInstallLinks(root); err != nil {
		result.Warning = "Een snelkoppeling kon niet worden verwijderd."
	}
	return result, nil
}

func (a *installer) maintenanceAPI(w http.ResponseWriter, r *http.Request, action string) {
	var q struct {
		Path, Serial string
		Slot         int
		Confirmed    bool
	}
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&q); err != nil {
		reject(w, 400, "Invalid request")
		return
	}
	switch action {
	case "api/bind-disc":
		paths, err := a.bindDisc(q.Slot, q.Path)
		replyAction(w, 200, paths, err)
	case "api/add-cd-media":
		replyAction(w, 204, nil, a.addBoundMedia(q.Path))
	case "api/assign-serial":
		replyAction(w, 204, nil, a.assignSerial(q.Path, q.Serial))
	case "api/uninstall":
		if !q.Confirmed {
			reject(w, 400, "Bevestig welke installatie je wilt verwijderen.")
			return
		}
		result, err := a.uninstall(q.Path)
		replyAction(w, 200, result, err)
	}
}
