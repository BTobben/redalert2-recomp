package main

import (
	"os"
	"path/filepath"
	"testing"
)

func TestLinuxUpdateBuilds64BitWithoutCDMedia(t *testing.T) {
	t.Setenv("PCRECOMP", "/legacy/toolkit")
	root := t.TempDir()
	log := filepath.Join(root, "setup.log")
	toolkit := filepath.Join(root, "bundled toolkit")
	if err := os.WriteFile(filepath.Join(root, "setup.sh"), []byte("printf '%s\\n' \"$@\" \"$PCRECOMP\""), 0644); err != nil {
		t.Fatal(err)
	}
	if err := buildCommand(root, log, toolkit, nil, "", true).Run(); err != nil {
		t.Fatal(err)
	}
	output, err := os.ReadFile(log)
	if err != nil {
		t.Fatal(err)
	}
	if want := "ra2\n--yes\n--linux64\n" + toolkit + "\n"; string(output) != want {
		t.Fatalf("build input: %q, want %q", output, want)
	}
}
