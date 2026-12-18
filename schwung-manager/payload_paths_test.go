package main

import (
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
)

// Upstream's payload_paths_test.go, adapted: this manager has no installer
// (getInstallSubdir, discoverInstalledModules), so the list it pins is the one
// lookup table every reader shares, moduleCategoryDirs. A module installed
// under utilities/ (component_type "utility") or other/ (a type the installer
// does not know) must be found by everything that looks a module up: its
// directory, its web panel (the Sound view asks /api/module-panel), its assets
// and its display name.

func TestPayloadPathsCoverEveryInstallSubdir(t *testing.T) {
	// Stock Schwung's getInstallSubdir range, plus the bare modules/ root.
	want := []string{"", "sound_generators", "audio_fx", "midi_fx", "utilities", "overtake", "tools", "other"}
	have := map[string]bool{}
	for _, d := range moduleCategoryDirs {
		have[d] = true
	}
	for _, d := range want {
		if !have[d] {
			t.Errorf("modules/%s is a place a module can be installed, and is not searched", d)
		}
	}
}

func TestPayloadPathsFindModuleUnderEveryDir(t *testing.T) {
	for _, cat := range []string{"utilities", "other"} {
		t.Run(cat, func(t *testing.T) {
			base := t.TempDir()
			dir := filepath.Join(base, "modules", cat, "widget")
			if err := os.MkdirAll(dir, 0o755); err != nil {
				t.Fatal(err)
			}
			for name, body := range map[string]string{
				"module.json": `{"id":"widget","name":"Widget","version":"1.0.0"}`,
				"web_ui.html": "<html></html>",
				"style.css":   "body{}",
			} {
				if err := os.WriteFile(filepath.Join(dir, name), []byte(body), 0o644); err != nil {
					t.Fatal(err)
				}
			}
			ru := &RemoteUI{basePath: base}
			app := &App{basePath: base, remoteUI: ru, logger: slog.New(slog.NewTextHandler(io.Discard, nil))}

			if got := app.findModuleDir("widget"); got != dir {
				t.Errorf("findModuleDir = %q, want %q", got, dir)
			}
			if got := ru.findModuleWebUI("widget"); got != "/api/remote-ui/module-assets/widget/web_ui.html" {
				t.Errorf("findModuleWebUI = %q", got)
			}
			if got := ru.findModuleWebUI("absent"); got != "" {
				t.Errorf("findModuleWebUI invented a URL for a module that is not there: %q", got)
			}
			if got := ru.moduleDisplayName("widget"); got != "Widget" {
				t.Errorf("moduleDisplayName = %q, want Widget", got)
			}

			mux := http.NewServeMux()
			mux.HandleFunc("GET /api/module-panel/{id}", app.handleAPIModulePanel)
			mux.HandleFunc("GET /api/remote-ui/module-assets/{id}/{filepath...}", app.handleModuleWebUIAsset)

			rec := httptest.NewRecorder()
			mux.ServeHTTP(rec, httptest.NewRequest("GET", "/api/module-panel/widget", nil))
			var resp map[string]string
			_ = json.Unmarshal(rec.Body.Bytes(), &resp)
			if resp["url"] != "/api/remote-ui/module-assets/widget/web_ui.html" {
				t.Errorf("/api/module-panel/widget = %s", rec.Body.String())
			}
			rec = httptest.NewRecorder()
			mux.ServeHTTP(rec, httptest.NewRequest("GET", "/api/remote-ui/module-assets/widget/style.css", nil))
			if rec.Code != http.StatusOK || rec.Body.String() != "body{}" {
				t.Errorf("module asset: %d %q", rec.Code, rec.Body.String())
			}
		})
	}
}
