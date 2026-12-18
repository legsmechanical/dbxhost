// Upstream's service API and page tests (#749), adapted: this manager has no
// sign-in and no module pages. The API is upstream's; from the network it
// sits behind CSRF like every other POST here, and from the device it is
// open, as upstream's is. The switches and the log live on the System page.
package main

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func newServiceAPIApp(t *testing.T) (*App, http.Handler) {
	t.Helper()
	app := newServicesApp(t)
	tmpl, err := loadTemplates()
	if err != nil {
		t.Fatal(err)
	}
	app.tmpl = tmpl
	mux := http.NewServeMux()
	app.registerServiceRoutes(mux)
	return app, buildHandler(mux, []string{"/data/UserData/"})
}

const fromDevice = "127.0.0.1:50000"
const fromNetwork = "192.168.1.20:50000"

// wired sends a request through the handler from the given address.
func wired(h http.Handler, r *http.Request, remote string) *httptest.ResponseRecorder {
	r.RemoteAddr = remote
	w := httptest.NewRecorder()
	h.ServeHTTP(w, r)
	return w
}

func TestServiceAPIListAndActionsFromDevice(t *testing.T) {
	app, h := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "api", `{"exec":"service.sh"}`, heartbeatScript)

	rec := wired(h, httptest.NewRequest("GET", "/api/services", nil), fromDevice)
	if rec.Code != http.StatusOK {
		t.Fatalf("GET /api/services = %d %s", rec.Code, rec.Body)
	}
	var list []map[string]any
	if err := json.Unmarshal(rec.Body.Bytes(), &list); err != nil {
		t.Fatal(err)
	}
	if len(list) != 1 {
		t.Fatalf("list = %v", list)
	}
	for _, key := range []string{"id", "name", "state", "restarts", "enabled", "update_added"} {
		if _, ok := list[0][key]; !ok {
			t.Errorf("list entry lacks %q: %v", key, list[0])
		}
	}
	if list[0]["state"] != svcNotEnabled {
		t.Errorf("state = %v", list[0]["state"])
	}

	// The installer's request: a bare POST from the device, no token, no CSRF.
	rec = wired(h, httptest.NewRequest("POST", "/api/services/api/enable", nil), fromDevice)
	if rec.Code != http.StatusOK {
		t.Fatalf("enable from the device = %d %s", rec.Code, rec.Body)
	}
	waitState(t, app, "api", svcRunning)

	rec = wired(h, httptest.NewRequest("POST", "/api/services/api/restart", nil), fromDevice)
	if rec.Code != http.StatusOK {
		t.Fatalf("restart = %d %s", rec.Code, rec.Body)
	}
	waitState(t, app, "api", svcRunning)

	rec = wired(h, httptest.NewRequest("POST", "/api/services/api/disable", nil), fromDevice)
	if rec.Code != http.StatusOK {
		t.Fatalf("disable = %d %s", rec.Code, rec.Body)
	}
	if s := serviceState(app, "api"); s != svcStopped {
		t.Errorf("state after disable = %q", s)
	}

	for path, want := range map[string]int{
		"/api/services/nope/enable":  http.StatusNotFound,
		"/api/services/api/frobnick": http.StatusNotFound,
		"/api/services/api/restart":  http.StatusConflict, // disabled
	} {
		rec = wired(h, httptest.NewRequest("POST", path, nil), fromDevice)
		if rec.Code != want {
			t.Errorf("POST %s = %d, want %d", path, rec.Code, want)
		}
	}
}

// From the network a POST needs the CSRF token, as every POST to this manager
// does (upstream: sign-in, which this manager does not have). A GET of the
// list is open, as every GET here is.
func TestServiceAPIFromNetworkNeedsCSRF(t *testing.T) {
	app, h := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "api", `{"exec":"service.sh"}`, heartbeatScript)
	rec := wired(h, httptest.NewRequest("POST", "/api/services/api/enable", nil), fromNetwork)
	if rec.Code != http.StatusForbidden {
		t.Fatalf("enable from the network without a token = %d, want 403", rec.Code)
	}
	if _, ok := recordOf(t, app, "api"); ok {
		t.Fatal("a refused request wrote a record")
	}
	// The System page's own form: cookie and token agree.
	r := httptest.NewRequest("POST", "/system/services/api/enable",
		strings.NewReader(url.Values{"csrf_token": {"tok"}}.Encode()))
	r.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	r.AddCookie(&http.Cookie{Name: "csrf_token", Value: "tok"})
	if rec := wired(h, r, fromNetwork); rec.Code != http.StatusSeeOther {
		t.Fatalf("form enable with a token = %d %s", rec.Code, rec.Body)
	}
	waitState(t, app, "api", svcRunning)
	// Loopback skips CSRF for the service API only.
	if rec := wired(h, httptest.NewRequest("POST", "/files/mkdir", nil), fromDevice); rec.Code != http.StatusForbidden {
		t.Errorf("a non-service POST from the device skipped CSRF (%d)", rec.Code)
	}
	if rec := wired(h, httptest.NewRequest("GET", "/api/services", nil), fromNetwork); rec.Code != http.StatusOK {
		t.Errorf("list from the network = %d", rec.Code)
	}
}

// The System page's form posts redirect back to the page with a flash.
func TestServiceFormActionRedirects(t *testing.T) {
	app, _ := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "form", `{"exec":"service.sh"}`, heartbeatScript)
	r := httptest.NewRequest("POST", "/system/services/form/enable", nil)
	r.SetPathValue("id", "form")
	r.SetPathValue("action", "enable")
	w := httptest.NewRecorder()
	app.handleSystemServiceAction(w, r)
	if w.Code != http.StatusSeeOther || !strings.HasPrefix(w.Header().Get("Location"), "/system?flash=") {
		t.Fatalf("= %d %q", w.Code, w.Header().Get("Location"))
	}
	waitState(t, app, "form", svcRunning)
}

func renderSystem(t *testing.T, app *App) string {
	t.Helper()
	w := httptest.NewRecorder()
	app.handleSystem(w, httptest.NewRequest("GET", "/system", nil))
	if w.Code != http.StatusOK {
		t.Fatalf("system page = %d", w.Code)
	}
	return w.Body.String()
}

func serviceLog(t *testing.T, app *App, id string) string {
	t.Helper()
	r := httptest.NewRequest("GET", "/system/services/"+id+"/log", nil)
	r.SetPathValue("id", id)
	w := httptest.NewRecorder()
	app.handleSystemServiceLog(w, r)
	return w.Body.String()
}

// Upstream's module-page state test, on the System page: each state with the
// right words and controls, and the log.
func TestSystemPageServiceStates(t *testing.T) {
	app, _ := newServiceAPIApp(t)
	app.services.clock = newSvcFakeClock()
	dir := plantServiceModule(t, svcBase(app), "utilities", "page", `{"exec":"service.sh"}`,
		"#!/bin/sh\necho hello-from-service\nwhile true; do sleep 0.05; done\n")

	type check struct {
		name     string
		setup    func()
		want     []string
		wantNone []string
	}
	checks := []check{
		{"not enabled", func() {},
			[]string{"Services", "Service found, not enabled", `action="/system/services/page/enable"`},
			[]string{`/services/page/disable"`}},
		{"update adds", func() {
			saveServiceRecords(svcBase(app), serviceRecords{"page": {UpdateAdded: true}})
		}, []string{"This update adds a background service", `/services/page/enable"`}, nil},
		{"running", func() {
			if err := app.services.Enable("page"); err != nil {
				t.Fatal(err)
			}
			waitState(t, app, "page", svcRunning)
			waitUntil(t, "log line", 5*time.Second, func() bool {
				b, _ := os.ReadFile(filepath.Join(svcBase(app), "services", "page.log"))
				return strings.Contains(string(b), "hello-from-service")
			})
		}, []string{"Running since", `/services/page/disable"`, `/services/page/restart"`, `hx-get="/system/services/page/log"`},
			[]string{"Service found, not enabled", "This update adds a background service"}},
		{"stopped", func() {
			if err := app.services.Disable("page"); err != nil {
				t.Fatal(err)
			}
		}, []string{"Stopped", `/services/page/enable"`}, []string{`/services/page/disable"`}},
	}
	for _, c := range checks {
		c.setup()
		body := renderSystem(t, app)
		for _, w := range c.want {
			if !strings.Contains(body, w) {
				t.Errorf("%s: page lacks %q", c.name, w)
			}
		}
		for _, w := range c.wantNone {
			if strings.Contains(body, w) {
				t.Errorf("%s: page has %q", c.name, w)
			}
		}
	}
	if got := serviceLog(t, app, "page"); !strings.Contains(got, "hello-from-service") {
		t.Errorf("log view = %q, want the service's output", got)
	}

	// failed, exited and invalid
	os.WriteFile(filepath.Join(dir, "service.sh"), []byte("#!/bin/sh\nexit 2\n"), 0o755)
	if err := app.services.Enable("page"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "page", svcFailed)
	body := renderSystem(t, app)
	for _, w := range []string{"Failed", "crashed 5 times", `/services/page/restart"`} {
		if !strings.Contains(body, w) {
			t.Errorf("failed: page lacks %q", w)
		}
	}

	os.WriteFile(filepath.Join(dir, "service.sh"), []byte("#!/bin/sh\nexit 0\n"), 0o755)
	if err := app.services.Restart("page"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "page", svcExited)
	if body := renderSystem(t, app); !strings.Contains(body, "Exited") {
		t.Error("exited: page lacks Exited")
	}

	os.WriteFile(filepath.Join(dir, "module.json"),
		[]byte(`{"id":"page","name":"page","service":{"exec":"/bin/sh"}}`), 0o644)
	body = renderSystem(t, app)
	if !strings.Contains(body, "refused") || !strings.Contains(body, "relative") {
		t.Error("invalid: page does not say why the service is refused")
	}
	if strings.Contains(body, `/services/page/enable"`) {
		t.Error("invalid: page offers Enable")
	}

	// missing: the module folder is gone, the record is kept, Forget offered.
	os.RemoveAll(dir)
	body = renderSystem(t, app)
	if !strings.Contains(body, "Module not installed") || !strings.Contains(body, "Forget this service") {
		t.Error("missing: page does not offer Forget")
	}
}

func TestSystemPageNoServices(t *testing.T) {
	app, _ := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "plain", "", "")
	if body := renderSystem(t, app); !strings.Contains(body, "No installed module runs a background service") {
		t.Error("system page does not say there are no services")
	}
}

func TestSystemPageListsServices(t *testing.T) {
	app, _ := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "sysa", `{"exec":"service.sh"}`, heartbeatScript)
	plantServiceModule(t, svcBase(app), "tools", "sysb", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("sysb"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "sysb", svcRunning)
	body := renderSystem(t, app)
	for _, want := range []string{"Services", "sysa name", "sysb name",
		"Service found, not enabled", "Running", "Restarts"} {
		if !strings.Contains(body, want) {
			t.Errorf("system page lacks %q", want)
		}
	}
}

// An id that is not a module id is refused by the API before it reaches a
// path.
func TestServiceAPIRefusesBadIDs(t *testing.T) {
	app, h := newServiceAPIApp(t)
	for _, id := range []string{"Bad.ID", "a%2F..%2Fb", "-x"} {
		rec := wired(h, httptest.NewRequest("POST", "/api/services/"+id+"/enable", nil), fromDevice)
		if rec.Code != http.StatusNotFound {
			t.Errorf("POST enable %q = %d, want 404", id, rec.Code)
		}
		if rec := wired(h, httptest.NewRequest("GET", "/system/services/"+id+"/log", nil), fromDevice); rec.Code != http.StatusNotFound {
			t.Errorf("GET log %q = %d, want 404", id, rec.Code)
		}
	}
	if _, err := os.Stat(filepath.Join(svcBase(app), "services")); err == nil {
		t.Error("a refused id created the services folder")
	}
	if got := app.services.logPath("../x"); got != "" {
		t.Errorf("logPath for a bad id = %q, want empty", got)
	}
}
