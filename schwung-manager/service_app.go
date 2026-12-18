// schwung-manager/service_app.go
//
// Module services as the rest of this manager sees them: upstream's JSON API
// (#749), for the device itself only.
//
// This host's web pages offer only what dAVEBOx offers on the device, and
// dAVEBOx has no screen for services, so there is no Services card: a
// service is switched on where its module is installed (Schwung's manager,
// the same services.json). During a session this manager only keeps the
// enabled ones running (service_supervisor.go). The API is upstream's, route
// for route, so an installer run over SSH works against a session unchanged;
// from the network it is refused, because upstream gates it behind a Move
// sign-in this manager does not have.
package main

import (
	"encoding/json"
	"errors"
	"net"
	"net/http"
	"strings"
)

// defaultServicesBase is the stock Schwung install. Modules are installed
// there, by stock's manager, and that is where services.json and
// services/<id>.{pid,log} live. This manager is started with -base set to its
// own install dir, so the services root is a setting of its own.
const defaultServicesBase = "/data/UserData/schwung"

// registerServiceRoutes adds the service API, answered only for the device
// itself (deviceOnly). A request from the device also skips CSRF
// (serviceAPIFromDeviceSkipsCSRF).
func (app *App) registerServiceRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /api/services", deviceOnly(app.handleAPIServices))
	mux.HandleFunc("POST /api/services/{id}/{action}", deviceOnly(app.handleAPIServiceAction))
}

// deviceOnly refuses a request that did not come over loopback.
func deviceOnly(h http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if !requestFromDevice(r) {
			writeServiceJSON(w, http.StatusForbidden, map[string]string{"error": "the service API answers the device itself only"})
			return
		}
		h(w, r)
	}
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
