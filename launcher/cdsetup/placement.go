package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"net/http"
	"os"
	"path/filepath"
	"strings"
)

type placementPlan struct {
	Destination string `json:"destination,omitempty"`
	Existing    bool   `json:"existing,omitempty"`
	Desktop     bool   `json:"desktop,omitempty"` // a link to the proposed installation is missing
	Menu        bool   `json:"menu,omitempty"`
}

func below(folder, path string) bool {
	if folder == "" || !filepath.IsAbs(folder) {
		return false
	}
	rel, err := filepath.Rel(folder, path)
	return err == nil && rel != "." && rel != ".." && !strings.HasPrefix(rel, ".."+string(os.PathSeparator))
}

// CMake and Ninja cache absolute paths. Keep the runnable host and its settings
// in both build folders; the next build will configure itself at its new path.
func skipCopy(rel string) bool {
	parts := strings.Split(filepath.ToSlash(rel), "/")
	switch parts[0] {
	case ".git", ".venv", ".vs":
		return true
	case "work":
		return len(parts) == 2 && parts[1] == ".cdsetup.lock"
	case "build", "build-game":
		if len(parts) < 2 {
			return false
		}
		switch strings.ToLower(parts[1]) {
		case "cmakefiles", "cmakecache.txt", "build.ninja", "cmake_install.cmake", ".ninja_deps", ".ninja_log":
			return true
		}
	}
	return false
}

func copyInstallation(ctx context.Context, src, dst string) error {
	if _, err := os.Lstat(dst); err == nil {
		return errors.New("De doelmap is al in gebruik.")
	} else if !errors.Is(err, fs.ErrNotExist) {
		return err
	}
	if below(src, dst) {
		return errors.New("De doelmap ligt binnen de bronmap.")
	}
	parent := filepath.Dir(dst)
	if err := os.MkdirAll(parent, 0755); err != nil {
		return err
	}
	stage, err := os.MkdirTemp(parent, ".ra2-install-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(stage)
	err = filepath.WalkDir(src, func(path string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if err = ctx.Err(); err != nil {
			return err
		}
		rel, err := filepath.Rel(src, path)
		if err != nil {
			return err
		}
		if rel == "." {
			return nil
		}
		if skipCopy(rel) {
			if d.IsDir() {
				return filepath.SkipDir
			}
			return nil
		}
		to := filepath.Join(stage, rel)
		if d.Type()&os.ModeSymlink != 0 {
			return fmt.Errorf("Linked file or folder: %s", rel)
		}
		if d.IsDir() {
			return os.Mkdir(to, 0755)
		}
		if !d.Type().IsRegular() {
			return fmt.Errorf("Unexpected file: %s", rel)
		}
		return copyInstallFile(path, to)
	})
	if err != nil {
		return err
	}
	if _, err = selectedRoot(stage); err != nil {
		return err
	}
	if err = ctx.Err(); err != nil {
		return err
	}
	return os.Rename(stage, dst)
}

func copyInstallFile(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	info, err := in.Stat()
	if err != nil {
		return err
	}
	out, err := os.OpenFile(dst, os.O_CREATE|os.O_EXCL|os.O_WRONLY, info.Mode().Perm())
	if err != nil {
		return err
	}
	n, err := io.Copy(out, in)
	err = errors.Join(err, out.Close())
	if err != nil {
		return err
	}
	after, err := in.Stat()
	if err != nil {
		return err
	}
	if n != info.Size() || n != after.Size() || !info.ModTime().Equal(after.ModTime()) {
		return fmt.Errorf("File changed during copy: %s", src)
	}
	return os.Chtimes(dst, info.ModTime(), info.ModTime())
}

func (a *installer) place(w http.ResponseWriter, r *http.Request) {
	var choice placementRequest
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&choice); err != nil {
		reject(w, 400, "Invalid request")
		return
	}
	result, err := a.placeInstallation(r.Context(), choice)
	replyAction(w, http.StatusOK, result, err)
}

type placementRequest struct {
	Path                    string
	Relocate, Desktop, Menu bool
}

func (a *installer) placeInstallation(ctx context.Context, choice placementRequest) (map[string]string, error) {
	root, err := selectedRoot(choice.Path)
	if err != nil {
		return nil, setupError{400, err.Error()}
	}
	a.mu.Lock()
	if a.picking || a.closing || a.state.Status == "running" {
		a.mu.Unlock()
		return nil, setupError{409, "Wacht tot de huidige actie is afgerond."}
	}
	a.picking = true
	a.mu.Unlock()
	defer func() { a.mu.Lock(); a.picking = false; a.mu.Unlock() }()
	source := a.snapshotState().linkSource(root)
	plan, err := inspectPlacement(root, source, choice.Relocate)
	if err != nil && (plan == nil || !choice.Relocate || choice.Desktop || choice.Menu) {
		return nil, setupError{500, err.Error()}
	}
	if plan == nil {
		return nil, setupError{400, "Windows only"}
	}
	target := root
	if choice.Relocate {
		if plan.Destination == "" || plan.Existing {
			return nil, setupError{409, "De doelmap is al in gebruik."}
		}
		target = plan.Destination
		if err = copyIdleInstallation(ctx, root, target); err != nil {
			return nil, setupError{409, err.Error()}
		}
	}
	result := map[string]string{"path": target}
	if err = installLinks(source, target, choice.Desktop, choice.Menu); err != nil {
		result["warning"] = err.Error()
	}
	return result, nil
}

func copyIdleInstallation(ctx context.Context, source, target string) error {
	release, err := reserveBuild(source)
	if err != nil {
		return err
	}
	defer release()
	return copyInstallation(ctx, source, target)
}

// Both frontends use the same decision for updates and rebuilds. Recheck the
// offered destination at submission so a newly occupied folder is never replaced.
type buildPlacement string

const (
	buildHere     buildPlacement = "here"
	copyThenBuild buildPlacement = "copy"
	buildExisting buildPlacement = "existing"
)

// Caller holds a.mu. Keep the UI responsive during a multi-GB copy while
// excluding competing actions until the caller starts the build.
func (a *installer) reserveBuildFolder(source string, choice buildPlacement) (string, func(), error) {
	target := source
	if choice != "" && choice != buildHere {
		offer := placementDestination(source)
		if offer.Destination == "" || (choice != copyThenBuild && choice != buildExisting) || offer.Existing != (choice == buildExisting) {
			return "", nil, errors.New("De gekozen programmamap is niet meer beschikbaar. Controleer de installatiemap opnieuw.")
		}
		target = offer.Destination
		if choice == copyThenBuild {
			a.picking = true
			a.mu.Unlock()
			err := copyIdleInstallation(context.Background(), source, target)
			a.mu.Lock()
			a.picking = false
			if err != nil {
				return "", nil, err
			}
		}
		var err error
		target, err = selectedRoot(target)
		if err != nil {
			return "", nil, err
		}
	}
	release, err := reserveBuild(target)
	return target, release, err
}

func (state setupState) linkSource(target string) string {
	if state.Status == "done" && state.copiedFrom != "" && strings.EqualFold(target, state.Target) {
		return state.copiedFrom
	}
	return target
}

// Inspect typical ZIP extraction names, including the double folder produced by
// Extract All. A renamed installation can still be selected in the folder picker.
func discoverInstalls(bundle string, folders ...string) []string {
	var found []string
	add := func(path string) {
		root, err := selectedRoot(path)
		if err != nil {
			return
		}
		for _, seen := range found {
			if strings.EqualFold(seen, root) {
				return
			}
		}
		found = append(found, root)
	}
	add(bundle)
	var scan func(string, int)
	scan = func(parent string, depth int) {
		if !filepath.IsAbs(parent) {
			return
		}
		entries, _ := os.ReadDir(parent)
		for _, e := range entries {
			if !e.IsDir() || !strings.Contains(strings.ToLower(e.Name()), "recomp") {
				continue
			}
			path := filepath.Join(parent, e.Name())
			add(path)
			if depth > 1 {
				scan(path, depth-1)
			}
		}
	}
	for _, folder := range folders {
		scan(folder, 2)
	}
	return found
}
