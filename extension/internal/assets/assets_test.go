package assets

import (
	"bytes"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

// The copies here must match the firmware's files ("make assets").
func TestSameAsTheFirmware(t *testing.T) {
	for _, dir := range []string{"lang", "skins"} {
		entries, err := files.ReadDir(dir)
		if err != nil {
			t.Fatal(err)
		}

		theirs, err := os.ReadDir(filepath.Join("..", "..", "..", "firmware", dir))
		if err != nil {
			t.Fatal(err)
		}

		if len(entries) != len(theirs) {
			t.Fatalf("%s: %d files here, %d in the firmware; run make assets", dir, len(entries), len(theirs))
		}

		for _, e := range entries {
			ours, _ := files.ReadFile(dir + "/" + e.Name())

			fw, err := os.ReadFile(filepath.Join("..", "..", "..", "firmware", dir, e.Name()))
			if err != nil || !bytes.Equal(ours, fw) {
				t.Errorf("%s/%s differs from the firmware; run make assets", dir, e.Name())
			}
		}
	}
}

func TestBuiltins(t *testing.T) {
	langs := BuiltinLanguages()
	if len(langs) != 2 || langs[0].ID != "en" || langs[1].ID != "de" {
		t.Fatalf("languages %+v", langs)
	}

	skins := BuiltinSkins()
	if len(skins) != 4 || skins[0].ID != DefaultSkin {
		t.Fatalf("skins %+v", skins)
	}

	// Every built-in file passes the check it asks of uploads.
	for _, l := range langs {
		raw, _ := BuiltinLanguage(l.ID)
		if _, rep, err := CheckLanguage(raw); err != nil || rep.Translated != rep.Total {
			t.Errorf("%s: %v %+v", l.ID, err, rep)
		}
	}

	for _, s := range skins {
		raw, _ := BuiltinSkin(s.ID)
		if _, _, err := CheckSkin(raw); err != nil {
			t.Errorf("%s: %v", s.ID, err)
		}
	}

	if _, ok := BuiltinLanguage("../x"); ok {
		t.Fatal("path in a code")
	}
}

func TestCheckLanguage(t *testing.T) {
	stored, rep, err := CheckLanguage([]byte(`{"format":"pss-lang/1","code":"fr","name":" Français ","texts":{
		"ok":"D'accord","home_title":"Balance à bobines","spool_remaining":"%s g restants",
		"cancel":"","old_key":"x"}}`))
	if err != nil {
		t.Fatal(err)
	}

	if rep.Translated != 3 || rep.Total != len(Keys()) || len(rep.Unknown) != 1 || rep.Name != "Français" {
		t.Fatalf("report %+v", rep)
	}

	// Stored in the order of en.json, without the unknown and empty ones.
	var f struct {
		Texts json.RawMessage `json:"texts"`
	}

	_ = json.Unmarshal(stored, &f)

	keys, _, _ := orderedTexts(f.Texts)
	if strings.Join(keys, ",") != "home_title,spool_remaining,ok" {
		t.Fatalf("keys %v", keys)
	}

	_, rep, err = CheckLanguage([]byte(`{"format":"pss-lang/1","code":"fr","name":"F","texts":{
		"spool_remaining":"%d g","spool_in_tool":"Dans %s","ok":"100 %%"}}`))
	if !errors.Is(err, ErrBadFile) || len(rep.Problems) != 2 {
		t.Fatalf("%v %+v", err, rep)
	}

	for _, raw := range []string{
		`{"format":"pss-lang/2","code":"fr","name":"F","texts":{}}`,
		`{"format":"pss-lang/1","code":"FR","name":"F","texts":{}}`,
		`{"format":"pss-lang/1","code":"fr","name":"","texts":{}}`,
		`{"format":"pss-lang/1","code":"fr","name":"F","texts":[]}`,
		`[`,
	} {
		if _, _, err := CheckLanguage([]byte(raw)); !errors.Is(err, ErrBadFile) {
			t.Errorf("%s: %v", raw, err)
		}
	}
}

func TestCheckSkin(t *testing.T) {
	stored, info, err := CheckSkin([]byte(`{"format":"pss-skin/1","id":"ocean","name":"Ocean",
		"colors":{"background":"#0b1520","accent":"#1E88E5"}}`))
	if err != nil || info.ID != "ocean" {
		t.Fatal(err, info)
	}

	if !strings.Contains(string(stored), `"accent": "#1E88E5",`+"\n"+`    "background": "#0B1520"`) {
		t.Fatalf("stored %s", stored)
	}

	for _, raw := range []string{
		`{"format":"pss-skin/1","id":"Ocean","name":"O","colors":{}}`,
		`{"format":"pss-skin/1","id":"o","name":"O","colors":{"accent":"blue"}}`,
		`{"format":"pss-skin/1","id":"o","name":"O","colors":{"glow":"#FFFFFF"}}`,
	} {
		if _, _, err := CheckSkin([]byte(raw)); !errors.Is(err, ErrBadFile) {
			t.Errorf("%s: %v", raw, err)
		}
	}

	if Rev([]byte("a")) == Rev([]byte("b")) || len(Rev(nil)) != 16 {
		t.Fatal("rev")
	}
}
