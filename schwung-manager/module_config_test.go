// Per-module settings (settings-schema.json -> config.json / secrets/).
//
// The first six tests are upstream's (templates_test.go at 527176883), taken
// whole. Not taken: the snapshot/restore-across-upgrade pair — this manager
// installs nothing, so that code is not here.
//
// The rest are this host's: the values land in the SAME files stock's manager
// writes and the module reads, through the modules/ mirror (a category is a
// symlink into stock's tree, or — for a split category — each entry is), and
// the form is on /config.

package main

import (
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestDiscoverModuleSchemas(t *testing.T) {
	tmp := t.TempDir()
	modDir := filepath.Join(tmp, "modules", "tools", "testmod")
	if err := os.MkdirAll(modDir, 0755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(modDir, "module.json"),
		[]byte(`{"id":"testmod","name":"Test Module","component_type":"tool"}`), 0644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(modDir, "settings-schema.json"),
		[]byte(`{"id":"testmod","label":"Test","items":[{"key":"foo","label":"Foo","type":"string","default":"bar"}]}`),
		0644); err != nil {
		t.Fatal(err)
	}

	schemas := discoverModuleSchemas(tmp)
	if len(schemas) != 1 {
		t.Fatalf("got %d schemas, want 1", len(schemas))
	}
	s := schemas[0]
	if s.ID != "testmod" || s.Name != "Test Module" {
		t.Errorf("schema id=%q name=%q", s.ID, s.Name)
	}
	if len(s.Sections) != 1 || len(s.Sections[0].Items) != 1 {
		t.Fatalf("flat items not normalized: %+v", s.Sections)
	}
	if s.Sections[0].Items[0].Key != "foo" {
		t.Errorf("item key=%q", s.Sections[0].Items[0].Key)
	}
}

func TestDiscoverModuleSchemas_RejectsIDMismatch(t *testing.T) {
	tmp := t.TempDir()
	modDir := filepath.Join(tmp, "modules", "tools", "realname")
	os.MkdirAll(modDir, 0755)
	// Declared ID does not match parent dir name — must be dropped.
	os.WriteFile(filepath.Join(modDir, "module.json"),
		[]byte(`{"id":"realname","component_type":"tool"}`), 0644)
	os.WriteFile(filepath.Join(modDir, "settings-schema.json"),
		[]byte(`{"id":"evil","items":[]}`), 0644)

	if got := len(discoverModuleSchemas(tmp)); got != 0 {
		t.Errorf("mismatched schema accepted: got %d schemas", got)
	}
}

func TestWriteModuleConfigAtomic(t *testing.T) {
	tmp := t.TempDir()
	if err := writeModuleConfigKey(tmp, "k1", "v1"); err != nil {
		t.Fatal(err)
	}
	cfg := readModuleConfig(tmp)
	if cfg["k1"] != "v1" {
		t.Fatalf("got %v", cfg)
	}
	if err := writeModuleConfigKey(tmp, "k2", 42); err != nil {
		t.Fatal(err)
	}
	cfg = readModuleConfig(tmp)
	if cfg["k1"] != "v1" || cfg["k2"].(float64) != 42 {
		t.Fatalf("got %v", cfg)
	}
}

func TestWriteModuleSecret(t *testing.T) {
	tmp := t.TempDir()
	if err := writeModuleSecret(tmp, "openai_api_key", "sk-abcdef  "); err != nil {
		t.Fatal(err)
	}
	if !isModuleSecretSet(tmp, "openai_api_key") {
		t.Fatal("is_set false after write")
	}
	data, err := os.ReadFile(filepath.Join(tmp, "secrets", "openai_api_key.txt"))
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "sk-abcdef" {
		t.Errorf("content %q not trimmed", string(data))
	}
	st, _ := os.Stat(filepath.Join(tmp, "secrets", "openai_api_key.txt"))
	if st.Mode().Perm() != 0600 {
		t.Errorf("mode=%o want 0600", st.Mode().Perm())
	}
	// Overwrite must succeed (pre-remove before O_EXCL open).
	if err := writeModuleSecret(tmp, "openai_api_key", "sk-new"); err != nil {
		t.Fatalf("overwrite: %v", err)
	}
	data, _ = os.ReadFile(filepath.Join(tmp, "secrets", "openai_api_key.txt"))
	if string(data) != "sk-new" {
		t.Errorf("overwrite content %q", string(data))
	}
}

func TestModuleIDFromPath(t *testing.T) {
	cases := []struct {
		path, want string
	}{
		{"/modules/guitar-tuner", "guitar-tuner"},
		{"/modules/guitar-tuner/settings/set", "guitar-tuner"},
		{"/modules/guitar-tuner/settings/values", "guitar-tuner"},
		{"/modules/", ""},
		{"/modules/BAD", ""},
		{"/modules/../etc", ""},
		{"/config/modules/guitar-tuner", ""},
		{"/config", ""},
	}
	for _, c := range cases {
		if got := moduleIDFromPath(c.path); got != c.want {
			t.Errorf("moduleIDFromPath(%q) = %q, want %q", c.path, got, c.want)
		}
	}
}

func TestResolveModuleDefaultSource_Containment(t *testing.T) {
	tmp := t.TempDir()
	if err := os.WriteFile(filepath.Join(tmp, "default.txt"), []byte("hello"), 0644); err != nil {
		t.Fatal(err)
	}
	if got := resolveModuleDefaultSource(tmp, "default.txt"); got != "hello" {
		t.Errorf("got %q", got)
	}
	if got := resolveModuleDefaultSource(tmp, "../outside.txt"); got != "" {
		t.Errorf("traversal allowed: %q", got)
	}
	if got := resolveModuleDefaultSource(tmp, "/etc/passwd"); got != "" {
		t.Errorf("absolute path allowed: %q", got)
	}
}

// ---- this host -------------------------------------------------------------

const settingsSchemaAll = `{"id":"%ID%","label":"%ID%","items":[
 {"key":"enabled","label":"Enabled","type":"bool","default":true},
 {"key":"mode","label":"Mode","type":"enum","options":["Off","Low","High"],"values":["off","low","high"],"default":"off"},
 {"key":"ratio","label":"Ratio","type":"float","min":0,"max":1,"step":0.01,"default":0.5},
 {"key":"count","label":"Count","type":"int","min":1,"max":8,"step":1,"default":2},
 {"key":"label","label":"Label","type":"string","default":""},
 {"key":"prompt","label":"Prompt","type":"textarea","rows":4,"default_source":"prompt.txt"},
 {"key":"api_key","label":"API Key","type":"password","help":"Get one at","help_url":"https://example.com/"}
]}`

// stockAndFork builds stock's tree and this host's beside it, linked the way
// layout-install.sh links them: audio_fx is a symlinked CATEGORY, tools is a
// split category whose entries are symlinks. Returns (stock, fork) bases.
func stockAndFork(t *testing.T) (string, string) {
	t.Helper()
	root := t.TempDir()
	stock := filepath.Join(root, "schwung")
	fork := filepath.Join(root, "daveboxSA")
	for _, m := range []struct{ cat, id, name string }{
		{"audio_fx", "fx-mod", "FX Mod"},
		{"tools", "tool-mod", "Tool Mod"},
	} {
		dir := filepath.Join(stock, "modules", m.cat, m.id)
		if err := os.MkdirAll(dir, 0o755); err != nil {
			t.Fatal(err)
		}
		os.WriteFile(filepath.Join(dir, "module.json"), []byte(`{"id":"`+m.id+`","name":"`+m.name+`"}`), 0o644)
		os.WriteFile(filepath.Join(dir, "settings-schema.json"), []byte(strings.ReplaceAll(settingsSchemaAll, "%ID%", m.id)), 0o644)
		os.WriteFile(filepath.Join(dir, "prompt.txt"), []byte("You are helpful."), 0o644)
	}
	// A module with no schema is not listed.
	os.MkdirAll(filepath.Join(stock, "modules", "audio_fx", "plain"), 0o755)
	if err := os.MkdirAll(filepath.Join(fork, "modules", "tools"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(filepath.Join(stock, "modules", "audio_fx"), filepath.Join(fork, "modules", "audio_fx")); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(filepath.Join(stock, "modules", "tools", "tool-mod"), filepath.Join(fork, "modules", "tools", "tool-mod")); err != nil {
		t.Fatal(err)
	}
	// A core schema left behind by an old install is not rendered.
	os.MkdirAll(filepath.Join(fork, "shared"), 0o755)
	os.WriteFile(filepath.Join(fork, "shared", "settings-schema.json"),
		[]byte(`[{"id":"display","label":"Display","items":[{"key":"label","label":"Core label","type":"int","min":0,"max":9}]}]`), 0o644)
	return stock, fork
}

func settingsMux(app *App) *http.ServeMux {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /config", app.handleConfig)
	mux.HandleFunc("GET /modules/{id}/settings/values", app.handleConfigModuleValues)
	mux.HandleFunc("POST /modules/{id}/settings/set", app.handleConfigModuleSet)
	mux.HandleFunc("POST /modules/{id}/settings/clear", app.handleConfigModuleClearSecret)
	return mux
}

func postSetting(t *testing.T, mux *http.ServeMux, path string, form url.Values) *httptest.ResponseRecorder {
	t.Helper()
	req := httptest.NewRequest("POST", path, strings.NewReader(form.Encode()))
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	req.Header.Set("X-CSRF-Token", "t")
	rec := httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	return rec
}

// A value set here is the value stock's manager and the module read, and a
// value stock wrote is the value shown here: one config.json, stock's.
func TestModuleSettingsShareStocksFiles(t *testing.T) {
	stock, fork := stockAndFork(t)
	app := &App{basePath: fork, logger: slog.New(slog.NewTextHandler(io.Discard, nil))}
	mux := settingsMux(app)

	for _, m := range []struct{ cat, id string }{{"audio_fx", "fx-mod"}, {"tools", "tool-mod"}} {
		stockDir := filepath.Join(stock, "modules", m.cat, m.id)
		for key, val := range map[string]string{"enabled": "false", "mode": "high", "ratio": "0.25", "count": "4", "label": "  hi  "} {
			if rec := postSetting(t, mux, "/modules/"+m.id+"/settings/set", url.Values{"key": {key}, "value": {val}}); rec.Code != 200 {
				t.Fatalf("%s set %s: %d %s", m.id, key, rec.Code, rec.Body.String())
			}
		}
		raw, err := os.ReadFile(filepath.Join(stockDir, "config.json"))
		if err != nil {
			t.Fatalf("%s: stock's config.json was not written: %v", m.id, err)
		}
		var cfg map[string]any
		if err := json.Unmarshal(raw, &cfg); err != nil {
			t.Fatalf("%s: config.json is not JSON: %s", m.id, raw)
		}
		want := map[string]any{"enabled": false, "mode": "high", "ratio": 0.25, "count": float64(4), "label": "hi"}
		for k, v := range want {
			if cfg[k] != v {
				t.Errorf("%s: stock's config.json %s = %#v, want %#v (typed as stock writes it)", m.id, k, cfg[k], v)
			}
		}
		if fi, err := os.Lstat(filepath.Join(stockDir, "config.json")); err != nil || !fi.Mode().IsRegular() {
			t.Errorf("%s: config.json is not a plain file in stock's module folder", m.id)
		}

		// A secret lands in stock's secrets/, 0600, and is never echoed.
		if rec := postSetting(t, mux, "/modules/"+m.id+"/settings/set", url.Values{"key": {"api_key"}, "value": {"sk-1"}}); rec.Code != 200 {
			t.Fatalf("secret set: %d", rec.Code)
		}
		sec := filepath.Join(stockDir, "secrets", "api_key.txt")
		if b, err := os.ReadFile(sec); err != nil || string(b) != "sk-1" {
			t.Errorf("%s: secret in stock's folder = %q, %v", m.id, b, err)
		}

		// Stock writes; this page reads it.
		os.WriteFile(filepath.Join(stockDir, "config.json"), []byte(`{"mode":"low","ratio":0.75}`), 0o644)
		rec := httptest.NewRecorder()
		mux.ServeHTTP(rec, httptest.NewRequest("GET", "/modules/"+m.id+"/settings/values", nil))
		var vals map[string]any
		json.Unmarshal(rec.Body.Bytes(), &vals)
		if vals["mode"] != "low" || vals["ratio"] != 0.75 {
			t.Errorf("%s: values = %v, want stock's mode=low ratio=0.75", m.id, vals)
		}
		if vals["count"] != float64(2) || vals["prompt"] != "You are helpful." {
			t.Errorf("%s: an unsaved key shows its default (count 2, prompt from default_source): %v", m.id, vals)
		}
		if vals["api_key__is_set"] != true {
			t.Errorf("%s: the secret reports set: %v", m.id, vals)
		}
		if strings.Contains(rec.Body.String(), "sk-1") {
			t.Errorf("%s: the values endpoint echoed the secret", m.id)
		}

		if rec := postSetting(t, mux, "/modules/"+m.id+"/settings/clear", url.Values{"key": {"api_key"}}); rec.Code != 200 {
			t.Fatalf("clear: %d", rec.Code)
		}
		if _, err := os.Stat(sec); !os.IsNotExist(err) {
			t.Errorf("%s: the secret was not cleared", m.id)
		}
	}

	// Validation: a key the schema does not declare, a module with no schema,
	// clearing a key that is not a password.
	if rec := postSetting(t, mux, "/modules/fx-mod/settings/set", url.Values{"key": {"nope"}, "value": {"1"}}); rec.Code != 400 {
		t.Errorf("an undeclared key was accepted: %d", rec.Code)
	}
	if rec := postSetting(t, mux, "/modules/plain/settings/set", url.Values{"key": {"enabled"}, "value": {"1"}}); rec.Code != 404 {
		t.Errorf("a module with no schema was written: %d", rec.Code)
	}
	if rec := postSetting(t, mux, "/modules/fx-mod/settings/clear", url.Values{"key": {"mode"}}); rec.Code != 400 {
		t.Errorf("clear on a non-password key: %d", rec.Code)
	}
}

// /config lists every installed module that declares settings, each field as
// its type, values as they are saved, a secret never in the page.
func TestConfigPageListsModuleSettings(t *testing.T) {
	stock, fork := stockAndFork(t)
	tmpl, err := loadTemplates()
	if err != nil {
		t.Fatal(err)
	}
	os.WriteFile(filepath.Join(stock, "modules", "audio_fx", "fx-mod", "config.json"), []byte(`{"mode":"high","ratio":0.25}`), 0o644)
	os.MkdirAll(filepath.Join(stock, "modules", "audio_fx", "fx-mod", "secrets"), 0o700)
	os.WriteFile(filepath.Join(stock, "modules", "audio_fx", "fx-mod", "secrets", "api_key.txt"), []byte("sk-secret"), 0o600)
	app := &App{basePath: fork, tmpl: tmpl, logger: slog.New(slog.NewTextHandler(io.Discard, nil))}
	rec := httptest.NewRecorder()
	settingsMux(app).ServeHTTP(rec, httptest.NewRequest("GET", "/config", nil))
	if rec.Code != 200 {
		t.Fatalf("GET /config: %d %s", rec.Code, rec.Body.String())
	}
	body := rec.Body.String()
	sec := func(id string) string {
		i := strings.Index(body, `data-module-id="`+id+`"`)
		if i < 0 {
			t.Fatalf("/config has no settings section for %s", id)
		}
		j := strings.Index(body[i:], "</section>")
		return body[i : i+j]
	}
	for _, id := range []string{"fx-mod", "tool-mod"} {
		s := sec(id)
		for _, want := range []string{
			`type="checkbox"`, `<select`, `<option value="high"`, `type="number"`, `step="0.01"`,
			`type="text"`, `<textarea`, `rows="4"`, `type="password"`, `Reset to default`,
			`https://example.com/`,
		} {
			if !strings.Contains(s, want) {
				t.Errorf("%s: the form is missing %q", id, want)
			}
		}
	}
	fx := sec("fx-mod")
	if !strings.Contains(fx, `<option value="high" selected`) {
		t.Error("the saved enum value is not the selected option")
	}
	if !strings.Contains(fx, `value="0.25"`) {
		t.Error("the saved float is not shown")
	}
	if !strings.Contains(fx, "FX Mod") {
		t.Error("the section is not named after the module")
	}
	if strings.Contains(body, "sk-secret") {
		t.Error("/config put a secret into the page")
	}
	if strings.Contains(body, `data-module-id="plain"`) {
		t.Error("a module with no schema got a section")
	}
	// The page has no host rows: dAVEBOx offers the host's settings on the
	// Move (Host Settings), and the web pages offer only what it offers there.
	for _, gone := range []string{`Core label`, `data-setting-key=`, `/config/set`, `/config/values`} {
		if strings.Contains(body, gone) {
			t.Errorf("/config still carries the host settings (%q)", gone)
		}
	}
}

// With no module that declares settings, the page says so and points at the
// Move for the host's own settings.
func TestConfigPageWithNoModuleSettings(t *testing.T) {
	dir := t.TempDir()
	app := &App{basePath: dir, logger: slog.New(slog.NewTextHandler(io.Discard, nil))}
	tmpl, err := loadTemplates()
	if err != nil {
		t.Fatal(err)
	}
	app.tmpl = tmpl
	rec := httptest.NewRecorder()
	settingsMux(app).ServeHTTP(rec, httptest.NewRequest("GET", "/config", nil))
	body := rec.Body.String()
	if rec.Code != 200 {
		t.Fatalf("/config = %d", rec.Code)
	}
	for _, want := range []string{"No installed module declares settings.", "Host Settings"} {
		if !strings.Contains(body, want) {
			t.Errorf("/config lacks %q", want)
		}
	}
	if strings.Contains(body, "setSetting(") || strings.Contains(body, "data-setting-key=") {
		t.Error("/config still carries the host settings form")
	}
}
