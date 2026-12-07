package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestMaintenanceBindingsAndSerial(t *testing.T) {
	root := t.TempDir()
	if err := os.Mkdir(filepath.Join(root, "game"), 0755); err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"run_lift.py", "game/game.exe", "allied.iso", "soviet.mdf"} {
		if err := os.WriteFile(filepath.Join(root, name), nil, 0600); err != nil {
			t.Fatal(err)
		}
	}
	a := &installer{root: root}
	allied, soviet := filepath.Join(root, "allied.iso"), filepath.Join(root, "soviet.mdf")
	if _, err := a.bindDisc(0, allied); err != nil {
		t.Fatal(err)
	}
	if _, err := a.bindDisc(1, allied); err == nil {
		t.Fatal("bound a duplicate disc")
	}
	if _, err := a.bindDisc(1, soviet); err != nil {
		t.Fatal(err)
	}
	if paths := discBindings(root); paths != [2]string{allied, soviet} {
		t.Fatal(paths)
	}
	if _, err := a.bindDisc(-1, ""); err != nil {
		t.Fatal(err)
	}
	if paths := discBindings(root); paths != [2]string{} {
		t.Fatal("bindings were not cleared")
	}
	if err := a.assignSerial(root, "1234\n[Other]"); err == nil {
		t.Fatal("invalid serial accepted")
	}
	if err := a.assignSerial(root, "11111-22222-33333-44444-55"); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(filepath.Join(root, "game", ".recomp-ra2.reg"))
	if err != nil || !strings.Contains(string(data), `"Serial"="1111122222333334444455"`) {
		t.Fatal("serial was not stored in the private registry file")
	}
}
