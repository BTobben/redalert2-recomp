package main

import (
	"context"
	"crypto/rand"
	"embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

//go:embed ui/*
var content embed.FS

var (
	stepPattern     = regexp.MustCompile(`^\[(\d+)/(\d+)\] (.+)`)
	buildPattern    = regexp.MustCompile(`^Build \[(\d+/\d+)\] `)
	liftPattern     = regexp.MustCompile(`^\[\*\]\s+(\d+)/(\d+) \(\d+ err\)`)
	progressPattern = regexp.MustCompile(`^Build progress (\d+)/(\d+) (\d+) (\d+)$`)
	ansiPattern     = regexp.MustCompile(`\x1b\[[0-9;?]*[ -/]*[@-~]`)
	errCancelled    = errors.New("picker cancelled")
)

type setupState struct {
	Discs            [2]string `json:"discImages"`
	copiedFrom       string
	folderDecided    bool
	BuildTasks       string          `json:"buildTasks,omitempty"` // Older frontends expose this task count.
	Candidates       []string        `json:"candidates,omitempty"`
	Preferred        string          `json:"preferred,omitempty"`
	Root             string          `json:"root"`
	Update           bool            `json:"update"`
	Target           string          `json:"target,omitempty"`
	Backup           string          `json:"backup,omitempty"`
	Status           string          `json:"status"`
	Step             int             `json:"step"`
	Total            int             `json:"total"`
	Progress         *phaseProgress  `json:"progress,omitempty"`
	Caption          string          `json:"caption"`
	StartedAt        int64           `json:"startedAt"`
	Log              []string        `json:"log"`
	Error            string          `json:"error"`
	Ready            bool            `json:"ready"`
	SourcesAvailable bool            `json:"sourcesAvailable"`
	HDReused         bool            `json:"hdReused,omitempty"`
	HDOnly           bool            `json:"hdOnly,omitempty"`
	HDOutput         string          `json:"hdOutput,omitempty"`
	HDError          string          `json:"hdError,omitempty"`
	HDFallback       bool            `json:"hdFallback,omitempty"`
	VisualPreviews   []previewResult `json:"visualPreviews,omitempty"`
}

type phaseProgress struct {
	measuredAt     time.Time
	Kind           string `json:"kind"`
	Done           int    `json:"done"`
	Total          int    `json:"total"`
	Percent        int    `json:"percent"`
	Seconds        int    `json:"seconds"`
	WaitingSeconds int    `json:"waitingSeconds,omitempty"`
	Jobs           int    `json:"jobs"`
}

func taskProgress(kind, done, total, seconds, jobs string) *phaseProgress {
	n, e1 := strconv.Atoi(done)
	t, e2 := strconv.Atoi(total)
	if e1 != nil || e2 != nil || n < 0 || t <= 0 || n > t || t > 1000000 {
		return nil
	}
	eta, _ := strconv.Atoi(seconds)
	workers, _ := strconv.Atoi(jobs)
	return &phaseProgress{measuredAt: time.Now(), Kind: kind, Done: n, Total: t, Percent: 100 * n / t, Seconds: eta, Jobs: workers}
}

// Age the prediction in the shared backend, even while Ninja has nothing to
// print. Once the estimate is overdue, show how long the count has stood still.
func (p phaseProgress) live(now time.Time) *phaseProgress {
	age := max(0, int(now.Sub(p.measuredAt)/time.Second))
	switch {
	case p.Done == p.Total:
		p.Seconds = 0
	case p.Seconds > age:
		p.Seconds -= age
	default:
		if p.Seconds > 0 || age >= 60 {
			p.WaitingSeconds = age
		}
		p.Seconds = 0
	}
	return &p
}

type installer struct {
	liftStarted time.Time
	root        string
	scratch     string
	snapshot    string
	stop        chan struct{}
	mu          sync.Mutex
	state       setupState
	picking     bool
	closing     bool
}

func main() {
	noBrowser := flag.Bool("no-browser", false, "show the local URL and keep the installer in this terminal")
	probeHDGPU := flag.Bool("probe-hd-gpu", false, "check for a discrete Vulkan GPU")
	prepareHD := flag.String("prepare-hd", "", "prepare HD artwork for this Recomp directory and exit")
	hdMethod := flag.String("hd-method", "auto", "artwork method for -prepare-hd: auto, cpu, learned, vulkan or off")
	terrainTile := flag.String("preview-terrain", "", "export a local terrain comparison for this TMP template, for example proad03.urb")
	terrainSource := flag.String("terrain-source", "", "original game directory or Recomp installation for -preview-terrain")
	terrainOutput := flag.String("terrain-output", "", "output directory for -preview-terrain")
	flag.Parse()
	if *terrainTile != "" {
		if err := previewTerrain(*terrainSource, *terrainOutput, *terrainTile); err != nil {
			log.Print(err)
			os.Exit(1)
		}
		return
	}
	if *prepareHD != "" {
		if err := prepareHDFromCLI(*prepareHD, *hdMethod); err != nil {
			log.Print(err)
			os.Exit(1)
		}
		return
	}
	if *probeHDGPU {
		if !discreteVulkanGPU() {
			os.Exit(1)
		}
		return
	}
	if err := run(*noBrowser); err != nil {
		log.Print(err)
		if !*noBrowser {
			showStartupError(err.Error())
		}
		os.Exit(1)
	}
}

func run(noBrowser bool) error {
	root, err := findRoot()
	if err != nil {
		return err
	}
	scratch, err := os.MkdirTemp("", "ra2-cd-setup-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(scratch)
	a := &installer{root: root, scratch: scratch, stop: make(chan struct{})}
	a.state = setupState{
		Discs: discBindings(root), Candidates: installCandidates(root), Preferred: preferredInstall(), Root: root, Status: "idle", Log: []string{},
		Ready: a.canPlay(), SourcesAvailable: a.sourcesAvailable(),
	}
	return runFrontend(a, noBrowser)
}

func runBrowser(a *installer, noBrowser bool) error {
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return err
	}
	defer listener.Close()
	var lastSeen atomic.Int64
	lastSeen.Store(time.Now().Unix())
	var token [24]byte
	if _, err := rand.Read(token[:]); err != nil {
		return err
	}
	prefix := "/" + hex.EncodeToString(token[:]) + "/"
	origin := "http://" + listener.Addr().String()
	assets, err := fs.Sub(content, "ui")
	if err != nil {
		return err
	}
	server := &http.Server{
		ReadHeaderTimeout: 5 * time.Second,
		IdleTimeout:       30 * time.Second,
		Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			if r.Host != listener.Addr().String() || !strings.HasPrefix(r.URL.Path, prefix) {
				http.NotFound(w, r)
				return
			}
			lastSeen.Store(time.Now().Unix())
			w.Header().Set("Cache-Control", "no-store")
			w.Header().Set("X-Content-Type-Options", "nosniff")
			w.Header().Set("Referrer-Policy", "no-referrer")
			w.Header().Set("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'; base-uri 'none'")
			path := strings.TrimPrefix(r.URL.Path, prefix)
			if strings.HasPrefix(path, "api/") {
				readOnly := path == "api/state" || path == "api/artwork-preview"
				if !readOnly && (r.Method != http.MethodPost || r.Header.Get("Origin") != origin) {
					reply(w, http.StatusForbidden, map[string]string{"error": "Deze actie is alleen beschikbaar in het installatievenster."})
					return
				}
				a.api(w, r, path)
				return
			}
			switch path {
			case "", "style.css", "app.js", "steel.webp", "favicon.ico":
				http.StripPrefix(strings.TrimSuffix(prefix, "/"), http.FileServer(http.FS(assets))).ServeHTTP(w, r)
			default:
				http.NotFound(w, r)
			}
		}),
	}
	url := origin + prefix
	fmt.Println(url)
	if !noBrowser {
		if err := openBrowser(url); err != nil {
			return err
		}
		go a.stopWhenIdle(&lastSeen)
	}
	shutdownDone := make(chan struct{})
	go func() {
		defer close(shutdownDone)
		<-a.stop
		ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		defer cancel()
		_ = server.Shutdown(ctx)
	}()
	if err := server.Serve(listener); !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	<-shutdownDone
	return nil
}

// Read a stable snapshot while a build or artwork job publishes updates.
func (a *installer) snapshotState() setupState {
	a.mu.Lock()
	defer a.mu.Unlock()
	state := a.state
	state.Log = append([]string(nil), state.Log...)
	if state.Progress != nil {
		state.Progress = state.Progress.live(time.Now())
	}
	return state
}

type setupError struct {
	code    int
	message string
}

func (e setupError) Error() string { return e.message }

func replyAction(w http.ResponseWriter, status int, result any, err error) {
	if err != nil {
		var issue setupError
		if errors.As(err, &issue) {
			reject(w, issue.code, issue.message)
		} else {
			reject(w, http.StatusInternalServerError, err.Error())
		}
		return
	}
	if status == http.StatusNoContent {
		w.WriteHeader(status)
	} else {
		reply(w, status, result)
	}
}

func (a *installer) play(root string) error {
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" || !regularFile(hostPath(root)) {
		return setupError{409, "Rond eerst de installatie af."}
	}
	cmd := exec.Command(hostPath(root), "--run")
	cmd.Dir = root
	if err := detached(cmd); err != nil {
		return fmt.Errorf("Red Alert 2 kon niet starten: %w", err)
	}
	return nil
}

func (a *installer) stopWhenIdle(lastSeen *atomic.Int64) {
	ticker := time.NewTicker(30 * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-a.stop:
			return
		case now := <-ticker.C:
			if now.Unix()-lastSeen.Load() < 180 {
				continue
			}
			a.mu.Lock()
			if !a.closing && !a.picking && a.state.Status != "running" {
				a.closing = true
				close(a.stop)
			}
			a.mu.Unlock()
		}
	}
}

func findRoot() (string, error) {
	exe, err := os.Executable()
	if err == nil {
		if resolved, err := filepath.EvalSymlinks(exe); err == nil {
			exe = resolved
		}
		dir := filepath.Dir(exe)
		if regularFile(filepath.Join(dir, "run_lift.py")) {
			return dir, nil
		}
	}
	dir, err := os.Getwd()
	if err == nil && regularFile(filepath.Join(dir, "run_lift.py")) {
		return dir, nil
	}
	return "", errors.New("Zet het installatieprogramma naast Setup.cmd en setup.sh in de uitgepakte Recomp-map.")
}

func regularFile(path string) bool {
	info, err := os.Stat(path)
	return err == nil && info.Mode().IsRegular()
}

func (a *installer) sourcesAvailable() bool {
	return regularFile(filepath.Join(a.root, "game", ".recomp-cd.json")) &&
		regularFile(filepath.Join(a.root, "game", "game.exe"))
}

func (a *installer) canPlay() bool {
	return a.sourcesAvailable() && regularFile(filepath.Join(a.root, gameExecutable))
}

func reply(w http.ResponseWriter, code int, value any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(value)
}

func reject(w http.ResponseWriter, code int, message string) {
	reply(w, code, map[string]string{"error": message})
}

func (a *installer) api(w http.ResponseWriter, r *http.Request, path string) {
	switch path {
	case "api/state":
		if r.Method != http.MethodGet {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		a.mu.Lock()
		defer a.mu.Unlock()
		reply(w, http.StatusOK, a.state)
	case "api/pick":
		kind := r.URL.Query().Get("kind")
		if kind != "folder" && kind != "image" && kind != "patch" && kind != "installation" && kind != "hd-source" {
			reject(w, http.StatusBadRequest, "Kies een station, map of image.")
			return
		}
		a.mu.Lock()
		if a.closing || a.picking || a.state.Status == "running" {
			a.mu.Unlock()
			reject(w, http.StatusConflict, "Wacht tot de huidige actie is afgerond.")
			return
		}
		a.picking = true
		a.mu.Unlock()
		selection, err := pickMedia(r.Context(), kind, r.URL.Query().Get("lang") == "en")
		a.mu.Lock()
		a.picking = false
		a.mu.Unlock()
		if errors.Is(err, errCancelled) {
			w.WriteHeader(http.StatusNoContent)
		} else if err != nil {
			reject(w, http.StatusInternalServerError, err.Error())
		} else {
			reply(w, http.StatusOK, map[string]string{"path": selection})
		}
	case "api/bind-disc", "api/add-cd-media", "api/assign-serial", "api/uninstall":
		a.maintenanceAPI(w, r, path)
	case "api/placement":
		a.place(w, r)
	case "api/location", "api/update", "api/display":
		a.updateAPI(w, r, path)
	case "api/hd-assets":
		a.startHDAssets(w, r)
	case "api/artwork-preview":
		if r.Method != http.MethodGet {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		a.serveVisualPreview(w, r)
	case "api/capture":
		a.capture(w, r)
	case "api/build":
		a.startBuild(w, r)
	case "api/play":
		if !a.canPlay() {
			reject(w, http.StatusConflict, "Rond eerst de installatie af.")
			return
		}
		replyAction(w, http.StatusNoContent, nil, a.play(a.root))
	case "api/close":
		a.mu.Lock()
		defer a.mu.Unlock()
		if a.state.Status == "running" || a.picking {
			reject(w, http.StatusConflict, "Wacht tot de huidige actie is afgerond.")
			return
		}
		w.WriteHeader(http.StatusNoContent)
		if !a.closing {
			a.closing = true
			close(a.stop)
		}
	default:
		http.NotFound(w, r)
	}
}

func validateMedia(path string) (string, error) {
	path = normalizeDrive(path)
	if path == "" || !filepath.IsAbs(path) {
		return "", errors.New("kies een volledig pad naar een station, map of image")
	}
	info, err := os.Stat(path)
	if err != nil {
		return "", errors.New("de gekozen locatie is niet leesbaar")
	}
	if info.IsDir() {
		return path, nil
	}
	if info.Mode().IsRegular() {
		switch strings.ToLower(filepath.Ext(path)) {
		case ".iso", ".mdf", ".mds":
			return path, nil
		}
	}
	return "", errors.New("kies een map of een ISO-, MDF- of MDS-bestand")
}

// Copy a mounted Allied disc so one optical drive can supply both discs.
func (a *installer) capture(w http.ResponseWriter, r *http.Request) {
	var request captureRequest
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&request); err != nil {
		reject(w, http.StatusBadRequest, "Kies het station met de Allied-cd.")
		return
	}
	replyAction(w, http.StatusNoContent, nil, a.captureAllied(request.Path))
}

type captureRequest struct {
	Path string `json:"path"`
}

func (a *installer) captureAllied(source string) error {
	path, err := validateMedia(source)
	if err != nil {
		return setupError{http.StatusBadRequest, "Kies het station met de Allied-cd."}
	}
	a.mu.Lock()
	if a.closing || a.picking || a.state.Status == "running" {
		a.mu.Unlock()
		return setupError{http.StatusConflict, "Wacht tot de huidige actie is afgerond."}
	}
	a.picking = true
	a.mu.Unlock()

	snapshot, err := captureDisc(path, a.scratch)
	a.mu.Lock()
	defer a.mu.Unlock()
	a.picking = false
	if err != nil {
		return setupError{http.StatusBadRequest, err.Error()}
	}
	if a.snapshot != "" {
		_ = os.RemoveAll(a.snapshot)
	}
	a.snapshot = snapshot
	return nil
}

func captureDisc(root, scratch string) (string, error) {
	root, err := filepath.EvalSymlinks(root)
	if err != nil {
		return "", err
	}
	entries, err := os.ReadDir(root)
	if err != nil {
		return "", errors.New("Kies het station met de Allied-cd.")
	}
	allied := false
	for _, entry := range entries {
		if entry.Type().IsRegular() && strings.EqualFold(entry.Name(), "ra1.dsk") {
			allied = true
		}
	}
	if !allied {
		return "", errors.New("Plaats de Allied-cd en kies de hoofdmap van het station.")
	}
	snapshot, err := os.MkdirTemp(scratch, "allied-")
	if err != nil {
		return "", err
	}
	// The importer reads INSTALL and the individual game archives at the root.
	// Keep the media's filenames and casing intact.
	err = filepath.WalkDir(root, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		rel, err := filepath.Rel(root, path)
		if err != nil {
			return err
		}
		target := filepath.Join(snapshot, rel)
		if entry.IsDir() {
			if rel == "." {
				return nil
			}
			if !strings.EqualFold(strings.SplitN(rel, string(os.PathSeparator), 2)[0], "install") {
				return filepath.SkipDir
			}
			return os.Mkdir(target, 0755)
		}
		if !entry.Type().IsRegular() {
			return nil
		}
		switch strings.ToLower(filepath.Ext(rel)) {
		case ".dsk", ".mix":
		default:
			if !strings.ContainsRune(rel, os.PathSeparator) {
				return nil
			}
		}
		return copyMediaFile(path, target)
	})
	if err != nil {
		_ = os.RemoveAll(snapshot)
		return "", fmt.Errorf("De Allied-cd kon niet worden gekopieerd: %w", err)
	}
	return snapshot, nil
}

func copyMediaFile(source, target string) error {
	input, err := os.Open(source)
	if err != nil {
		return err
	}
	defer input.Close()
	output, err := os.Create(target)
	if err != nil {
		return err
	}
	_, err = io.Copy(output, input)
	return errors.Join(err, output.Close())
}

func (a *installer) startBuild(w http.ResponseWriter, r *http.Request) {
	var request installRequest
	if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 32<<10)).Decode(&request); err != nil {
		reject(w, http.StatusBadRequest, "De cd-keuze kon niet worden gelezen.")
		return
	}
	err := a.install(request)
	replyAction(w, http.StatusAccepted, a.snapshotState(), err)
}

type installRequest struct {
	Placement   buildPlacement
	Discs       [2]string `json:"discs"`
	Reuse       bool      `json:"reuse"`
	UseSnapshot bool      `json:"useSnapshot"`
	Patch       string    `json:"patch"`
	hdRequest
}

func (a *installer) install(request installRequest) error {
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.closing || a.picking || a.state.Status == "running" {
		return setupError{http.StatusConflict, "Wacht tot de huidige actie is afgerond."}
	}
	var discs []string
	if request.Patch != "" && !request.Reuse {
		if !filepath.IsAbs(request.Patch) || !strings.EqualFold(filepath.Ext(request.Patch), ".exe") || !regularFile(request.Patch) {
			return setupError{http.StatusBadRequest, "Kies het officiële Engelstalige 1.006-updatebestand."}
		}
	}
	if request.Reuse {
		if !a.sourcesAvailable() {
			return setupError{http.StatusConflict, "Kies de twee cd’s om de installatie te beginnen."}
		}
	} else {
		if request.UseSnapshot {
			if a.snapshot == "" {
				return setupError{http.StatusBadRequest, "Lees eerst de Allied-cd in."}
			}
			request.Discs[0] = a.snapshot
		}
		var infos [2]os.FileInfo
		for i, path := range request.Discs {
			path, err := validateMedia(path)
			if err != nil {
				return setupError{http.StatusBadRequest, fmt.Sprintf("Cd %d: %s.", i+1, err)}
			}
			discs = append(discs, path)
			infos[i], _ = os.Stat(path)
		}
		if infos[0] != nil && infos[1] != nil && os.SameFile(infos[0], infos[1]) {
			return setupError{http.StatusBadRequest, "Kies voor elke cd een eigen bron."}
		}
	}
	hd, err := request.hdRequest.checked()
	if err != nil {
		return setupError{http.StatusBadRequest, err.Error()}
	}
	if request.Placement != "" && !request.Reuse {
		return setupError{http.StatusBadRequest, "Selecteer een bestaande installatie om opnieuw te bouwen."}
	}
	root, release, err := a.reserveBuildFolder(a.root, request.Placement)
	if err != nil {
		return setupError{http.StatusConflict, err.Error()}
	}
	var prepare func() (string, error)
	if request.Placement == buildExisting {
		prepare = a.prepareUpdate(root)
	}
	a.beginBuild(root, discs, request.Patch, release, false, prepare, hd, nil)
	a.state.folderDecided = request.Reuse
	if request.Placement == copyThenBuild {
		a.state.copiedFrom = a.root
	}
	return nil
}

// Caller holds a.mu and the target installation lock.
func (a *installer) beginBuild(root string, discs []string, patch string, release func(), update bool, prepare func() (string, error), hd hdRequest, display *updateRequest) {
	a.state = setupState{
		Discs: a.state.Discs, Candidates: a.state.Candidates, Preferred: a.state.Preferred, Root: a.root, Target: root, Update: update || root != a.root, Status: "running", Caption: "Installatie voorbereiden", StartedAt: time.Now().Unix(),
		Log: []string{}, SourcesAvailable: a.sourcesAvailable(),
	}
	go func() {
		var err error
		var backup string
		if prepare != nil {
			a.record("Checking installation and applying update files…")
			backup, err = prepare()
			a.mu.Lock()
			a.state.Backup = backup
			a.mu.Unlock()
		}
		if err == nil {
			err = a.build(root, discs, patch, update)
		}
		if err == nil {
			a.mu.Lock()
			a.state.Progress, a.state.BuildTasks = nil, ""
			a.state.Caption = "Installatie afronden"
			a.mu.Unlock()
		}
		if err == nil && !regularFile(filepath.Join(root, gameExecutable)) {
			err = errors.New("De build eindigde zonder een speelbare installatie.")
		}
		if err == nil && display != nil {
			var settings []change
			settings, err = displayChanges(root, *display)
			if err == nil {
				backup, err = applyChangesWithBackup(root, backup, settings)
			}
			if err != nil {
				err = fmt.Errorf("Could not save display settings after the build. %w", err)
			}
		}
		if err == nil {
			a.prepareHD(root, hd)
		}
		a.mu.Lock()
		defer a.mu.Unlock()
		release()
		a.state.Backup = backup
		a.state.SourcesAvailable = a.sourcesAvailable()
		if err != nil {
			a.state.Status = "error"
			a.state.Error = err.Error()
		} else {
			a.state.Status = "done"
			a.state.Ready = a.canPlay()
		}
	}()
}

func (a *installer) build(root string, discs []string, patch string, update bool) error {
	dir, err := os.MkdirTemp("", "ra2-cd-setup-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	path := filepath.Join(dir, "setup.log")
	toolkit := filepath.Join(a.root, "pcrecomp")
	if !regularFile(filepath.Join(toolkit, "tools", "lift", "lift32.py")) {
		toolkit = ""
	} else if runtime.GOOS == "windows" {
		toolkit, err = stageBundledToolkit(root, toolkit)
		if err != nil {
			return fmt.Errorf("Could not prepare the bundled build tools: %w", err)
		}
	}
	cmd := buildCommand(root, path, toolkit, discs, patch, update)
	if err := cmd.Start(); err != nil {
		return err
	}
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()

	ticker := time.NewTicker(400 * time.Millisecond)
	defer ticker.Stop()
	var file *os.File
	defer func() {
		if file != nil {
			_ = file.Close()
		}
	}()
	var pending []byte
	read := func(final bool) {
		if file == nil {
			file, _ = os.Open(path)
		}
		if file == nil {
			return
		}
		var buffer [8192]byte
		for {
			n, err := file.Read(buffer[:])
			for _, b := range buffer[:n] {
				if b == '\n' {
					a.record(string(pending))
					pending = pending[:0]
				} else if len(pending) < 8192 {
					pending = append(pending, b)
				}
			}
			if err != nil || n == 0 {
				break
			}
		}
		if final && len(pending) != 0 {
			a.record(string(pending))
		}
	}
	for {
		select {
		case <-ticker.C:
			read(false)
		case err := <-done:
			read(true)
			if err != nil {
				if output, ok := err.(*exec.ExitError); ok && output.ExitCode() == 1223 {
					return errors.New("Windows heeft het verzoek om toestemming geannuleerd.")
				}
				return fmt.Errorf("Installatie afgebroken (%w). Bekijk het installatielog voor de laatste stap.", err)
			}
			return nil
		}
	}
}

func pickerTitle(kind string, english bool) string {
	titles := map[string][2]string{
		"folder":       {"Kies een cd-station of map", "Select a CD drive or folder"},
		"hd-source":    {"Kies je map met PNG’s", "Select your PNG folder"},
		"installation": {"Kies de Recomp-installatiemap", "Select the Recomp installation folder"},
		"patch":        {"Kies de officiële 1.006-update", "Select the official 1.006 update"},
		"image":        {"Kies een cd-image", "Select a disc image"},
	}
	if english {
		return titles[kind][1]
	}
	return titles[kind][0]
}

func (a *installer) record(line string) {
	line = strings.TrimSpace(strings.TrimPrefix(ansiPattern.ReplaceAllString(line, ""), "\ufeff"))
	if line == "" {
		return
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if m := stepPattern.FindStringSubmatch(line); m != nil {
		a.state.Step, _ = strconv.Atoi(m[1])
		a.state.Total, _ = strconv.Atoi(m[2])
		a.state.Caption = m[3]
		a.liftStarted = time.Time{}
		a.state.Progress, a.state.BuildTasks = nil, ""
	} else if strings.HasPrefix(line, "[*] split entries (") {
		// Function discovery finishes here. Its one-off cost does not recur for each chunk.
		a.liftStarted = time.Now()
	} else if strings.HasPrefix(line, "Compiling with ") && strings.HasSuffix(line, " parallel job(s).") {
		// The build wrapper emits this again before a compiler retry.
		a.state.Progress, a.state.BuildTasks = nil, ""
	} else if m := liftPattern.FindStringSubmatch(line); m != nil {
		p := taskProgress("lift", m[1], m[2], "", "1")
		if p != nil {
			if p.Done > 0 && !a.liftStarted.IsZero() {
				seconds := time.Since(a.liftStarted).Seconds()
				if seconds >= 5 {
					p.Seconds = int(seconds * float64(p.Total-p.Done) / float64(p.Done))
				}
			}
			a.setProgress(p)
		}
	} else if m := buildPattern.FindStringSubmatch(line); m != nil {
		if a.state.BuildTasks != m[1] {
			done, total, _ := strings.Cut(m[1], "/")
			a.state.BuildTasks = m[1]
			a.setProgress(taskProgress("compile", done, total, "", ""))
		}
	} else if m := progressPattern.FindStringSubmatch(line); m != nil {
		a.state.BuildTasks = m[1] + "/" + m[2]
		a.setProgress(taskProgress("compile", m[1], m[2], m[3], m[4]))
		return
	}
	if len(a.state.Log) == 160 {
		copy(a.state.Log, a.state.Log[1:])
		a.state.Log = a.state.Log[:159]
	}
	a.state.Log = append(a.state.Log, line)
}

// Ninja can report a raw counter and then a measured estimate for the same
// completed task. Keep the time of the counter advance across both reports.
func (a *installer) setProgress(p *phaseProgress) {
	previous := a.state.Progress
	if p != nil && previous != nil && p.Kind == previous.Kind && p.Done == previous.Done && p.Total == previous.Total {
		p.measuredAt = previous.measuredAt
	}
	a.state.Progress = p
}

// A browser or dialog can use stderr without writing into the setup log.
func detached(cmd *exec.Cmd) error {
	if err := cmd.Start(); err != nil {
		return err
	}
	go func() { _ = cmd.Wait() }()
	return nil
}
