// Upstream's service API tests (#749), adapted: this manager has no sign-in
// and no Services card. The API is upstream's and answers the device itself
// only (an installer over SSH); from the network it is refused. The System
// page shows no services: dAVEBOx has no screen for them.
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
	r.Host = "move.local:7700" // the manager answers the network only under the device's own names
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

// From the network the API answers nothing, with or without a CSRF token:
// upstream gates it behind a Move sign-in this manager does not have.
func TestServiceAPIIsDeviceOnly(t *testing.T) {
	app, h := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "api", `{"exec":"service.sh"}`, heartbeatScript)
	if rec := wired(h, httptest.NewRequest("POST", "/api/services/api/enable", nil), fromNetwork); rec.Code != http.StatusForbidden {
		t.Fatalf("enable from the network without a token = %d, want 403", rec.Code)
	}
	r := httptest.NewRequest("POST", "/api/services/api/enable",
		strings.NewReader(url.Values{"csrf_token": {"tok"}}.Encode()))
	r.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	r.AddCookie(&http.Cookie{Name: "csrf_token", Value: "tok"})
	r.Header.Set("X-CSRF-Token", "tok")
	if rec := wired(h, r, fromNetwork); rec.Code != http.StatusForbidden {
		t.Fatalf("enable from the network WITH a token = %d, want 403", rec.Code)
	}
	if _, ok := recordOf(t, app, "api"); ok {
		t.Fatal("a refused request wrote a record")
	}
	if rec := wired(h, httptest.NewRequest("GET", "/api/services", nil), fromNetwork); rec.Code != http.StatusForbidden {
		t.Errorf("list from the network = %d, want 403", rec.Code)
	}
	// The System page's old switches are gone.
	for _, path := range []string{"/system/services/api/enable", "/system/services/api/log"} {
		method := "POST"
		if strings.HasSuffix(path, "/log") {
			method = "GET"
		}
		if rec := wired(h, httptest.NewRequest(method, path, nil), fromDevice); rec.Code == http.StatusOK || rec.Code == http.StatusSeeOther {
			t.Errorf("%s %s still answers (%d)", method, path, rec.Code)
		}
	}
	// Loopback skips CSRF for the service API only.
	if rec := wired(h, httptest.NewRequest("POST", "/files/mkdir", nil), fromDevice); rec.Code != http.StatusForbidden {
		t.Errorf("a non-service POST from the device skipped CSRF (%d)", rec.Code)
	}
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

// An id that is not a module id is refused by the API before it reaches a
// path.
func TestServiceAPIRefusesBadIDs(t *testing.T) {
	app, h := newServiceAPIApp(t)
	for _, id := range []string{"Bad.ID", "a%2F..%2Fb", "-x"} {
		rec := wired(h, httptest.NewRequest("POST", "/api/services/"+id+"/enable", nil), fromDevice)
		if rec.Code != http.StatusNotFound {
			t.Errorf("POST enable %q = %d, want 404", id, rec.Code)
		}
	}
	if _, err := os.Stat(filepath.Join(svcBase(app), "services")); err == nil {
		t.Error("a refused id created the services folder")
	}
	if got := app.services.logPath("../x"); got != "" {
		t.Errorf("logPath for a bad id = %q, want empty", got)
	}
}

// The System page carries no Services card, whatever is installed or running.
func TestSystemPageHasNoServicesCard(t *testing.T) {
	app, _ := newServiceAPIApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "sysa", `{"exec":"service.sh"}`, heartbeatScript)
	plantServiceModule(t, svcBase(app), "tools", "sysb", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("sysb"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "sysb", svcRunning)
	body := renderSystem(t, app)
	for _, gone := range []string{"services-heading", "/system/services/", "sysa name", "sysb name",
		"Service found, not enabled", "No installed module runs a background service"} {
		if strings.Contains(body, gone) {
			t.Errorf("system page still shows %q", gone)
		}
	}
}
