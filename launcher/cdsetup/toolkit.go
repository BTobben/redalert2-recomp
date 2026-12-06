package main

import (
	"encoding/hex"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
)

const bundledRevisionFile = "RECOMP_BUNDLED_REVISION"

// Keep CMake's absolute toolkit path stable across releases unpacked in
// different locations. The caller holds the installation's build lock.
func stageBundledToolkit(root, source string) (string, error) {
	marker, err := os.ReadFile(filepath.Join(source, bundledRevisionFile))
	if errors.Is(err, fs.ErrNotExist) {
		return source, nil // A developer-supplied toolkit checkout.
	}
	if err != nil {
		return "", err
	}
	revision := strings.ToLower(strings.TrimSpace(string(marker)))
	if value, err := hex.DecodeString(revision); err != nil || len(value) != 20 {
		return "", errors.New("invalid bundled toolkit revision")
	}
	work := filepath.Join(root, "work")
	if err := os.MkdirAll(work, 0755); err != nil {
		return "", err
	}
	work, err = filepath.EvalSymlinks(work)
	if err != nil {
		return "", err
	}
	if !below(root, work) {
		return "", fmt.Errorf("build work folder lies outside the installation: %s", work)
	}
	destination := filepath.Join(work, "pcrecomp-"+revision)
	if info, err := os.Lstat(destination); err == nil {
		if info.IsDir() {
			cached, err := os.ReadFile(filepath.Join(destination, bundledRevisionFile))
			if err == nil && strings.EqualFold(strings.TrimSpace(string(cached)), revision) &&
				regularFile(filepath.Join(destination, "tools", "lift", "lift32.py")) &&
				regularFile(filepath.Join(destination, "runtime", "native32", "native32.c")) {
				return destination, nil
			}
		}
		return "", fmt.Errorf("bundled toolkit cache is incomplete: %s", destination)
	} else if !errors.Is(err, fs.ErrNotExist) {
		return "", err
	}

	stage, err := os.MkdirTemp(work, ".pcrecomp-")
	if err != nil {
		return "", err
	}
	defer os.RemoveAll(stage)
	err = filepath.WalkDir(source, func(path string, entry fs.DirEntry, err error) error {
		if err != nil || path == source {
			return err
		}
		rel, err := filepath.Rel(source, path)
		if err != nil {
			return err
		}
		to := filepath.Join(stage, rel)
		if entry.IsDir() {
			return os.Mkdir(to, 0755)
		}
		if !entry.Type().IsRegular() {
			return fmt.Errorf("unexpected bundled toolkit file: %s", rel)
		}
		return copyInstallFile(path, to)
	})
	if err != nil {
		return "", err
	}
	if err := os.Rename(stage, destination); err != nil {
		return "", err
	}
	return destination, nil
}
