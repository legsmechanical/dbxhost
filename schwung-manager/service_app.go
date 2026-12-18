// schwung-manager/service_app.go
//
// Module services as the rest of this manager sees them: upstream's JSON API
// (#749), and the System page's Services card with its switches.
//
// Upstream puts the switches and the log on the module page. This manager has
// no module pages, so the System page carries them; the API is upstream's,
// route for route, so an installer or script written for stock Schwung works
// against a dAVEBOx session unchanged.
package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/http"
	"net/url"
	"strings"
)

// defaultServicesBase is the stock Schwung install. Modules are installed
// there, by stock's manager, and that is where services.json and
// services/<id>.{pid,log} live. This manager is started with -base set to its
// own install dir, so the services root is a setting of its own.
const defaultServicesBase = "/data/UserData/schwung"

// registerServiceRoutes adds the service API and the System page's actions.
// CSRF comes from the handler chain like every other route; a request from the
// device itself to the API skips it (serviceAPIFromDeviceSkipsCSRF).
func (app *App) registerServiceRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /api/services", app.handleAPIServices)
	mux.HandleFunc("POST /api/services/{id}/{action}", app.handleAPIServiceAction)
	mux.HandleFunc("POST /system/services/{id}/{action}", app.handleSystemServiceAction)
	mux.HandleFunc("GET /system/services/{id}/log", app.handleSystemServiceLog)
}

// serviceAPIFromDeviceSkipsCSRF lets a POST to /api/services/ that comes from
// the device itself (loopback) through without the CSRF token, as upstream's
// manager does, so an installer working over SSH enables its service with one
// wget. Everything else goes through withCSRF. A request from the network
// still needs the token; no browser runs on the device, so a loopback request
// cannot be a cross-site one.
func serviceAPIFromDeviceSkipsCSRF(withCSRF, withoutCSRF http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method == http.MethodPost && strings.HasPrefix(r.URL.Path, "/api/services/") && requestFromDevice(r) {
			withoutCSRF.ServeHTTP(w, r)
			return
		}
		withCSRF.ServeHTTP(w, r)
	})
}

// requestFromDevice reports whether a request came over loopback.
func requestFromDevice(r *http.Request) bool {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	ip := net.ParseIP(host)
	return ip != nil && ip.IsLoopback()
}

// serviceAction runs enable, disable or restart. found is false for an
// unknown action.
func (app *App) serviceAction(id, action string) (found bool, err error) {
	switch action {
	case "enable":
		return true, app.services.Enable(id)
	case "disable":
		return true, app.services.Disable(id)
	case "restart":
		return true, app.services.Restart(id)
	}
	return false, nil
}

func (app *App) handleAPIServices(w http.ResponseWriter, r *http.Request) {
	list := app.services.List()
	if list == nil {
		list = []ServiceInfo{}
	}
	writeServiceJSON(w, http.StatusOK, list)
}

func (app *App) handleAPIServiceAction(w http.ResponseWriter, r *http.Request) {
	id, action := r.PathValue("id"), r.PathValue("action")
	if !serviceIDRe.MatchString(id) {
		writeServiceJSON(w, http.StatusNotFound, map[string]string{"error": "not a module id"})
		return
	}
	found, err := app.serviceAction(id, action)
	switch {
	case !found:
		writeServiceJSON(w, http.StatusNotFound, map[string]string{"error": "unknown action " + action})
		return
	case errors.Is(err, errNoService):
		writeServiceJSON(w, http.StatusNotFound, map[string]string{"error": err.Error()})
		return
	case err != nil:
		writeServiceJSON(w, http.StatusConflict, map[string]string{"error": err.Error()})
		return
	}
	app.logger.Info("service action", "id", id, "action", action)
	info, _ := app.services.Info(id)
	writeServiceJSON(w, http.StatusOK, info)
}

func writeServiceJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

// handleSystemServiceAction is the System page's Enable, Disable, Restart and
// Forget (Disable of a module no longer on disk), back to the page with a
// flash.
func (app *App) handleSystemServiceAction(w http.ResponseWriter, r *http.Request) {
	id, action := r.PathValue("id"), r.PathValue("action")
	if !serviceIDRe.MatchString(id) {
		http.NotFound(w, r)
		return
	}
	found, err := app.serviceAction(id, action)
	if !found {
		http.NotFound(w, r)
		return
	}
	msg := map[string]string{
		"enable":  "Service enabled",
		"disable": "Service disabled",
		"restart": "Service restarted",
	}[action]
	if err != nil {
		msg = "Service " + action + " failed: " + err.Error()
	} else {
		app.logger.Info("service action", "id", id, "action", action)
	}
	http.Redirect(w, r, "/system?flash="+url.QueryEscape(fmt.Sprintf("%s: %s", id, msg)), http.StatusSeeOther)
}

// serviceLogLines is how much of a service's log the System page shows.
const serviceLogLines = 50

// handleSystemServiceLog answers the last lines of one service's log, as text.
func (app *App) handleSystemServiceLog(w http.ResponseWriter, r *http.Request) {
	if app.services == nil {
		http.NotFound(w, r)
		return
	}
	p := app.services.logPath(r.PathValue("id"))
	if p == "" {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	lines := tailLines(p, serviceLogLines)
	if len(lines) == 0 {
		fmt.Fprint(w, "(no log yet)")
		return
	}
	fmt.Fprint(w, strings.Join(lines, "\n"))
}
