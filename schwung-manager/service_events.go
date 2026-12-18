// schwung-manager/service_events.go
//
// What the user's switch does to services.json, ported from upstream (#749).
// The rules are upstream's (docs/MODULES.md, "`service`: a background
// process"):
//
//	service on disk with no record         -> "not enabled", never started
//	disable / enable                       -> off and stopped / on and started
//	module removed by other means          -> stopped, record kept
//
// This manager installs, updates and uninstalls no modules (stock Schwung's
// manager does), so upstream's install-time rules (BeforeInstall,
// AfterInstall, Uninstalled) have no caller here and are not carried. The
// records they write are read here exactly as stock's manager reads them.
package main

import (
	"errors"
	"fmt"
	"os"
	"sort"
	"time"
)

// ServiceInfo is one service as the API and the pages show it.
type ServiceInfo struct {
	ID          string    `json:"id"`
	Name        string    `json:"name"`
	State       string    `json:"state"`
	Since       time.Time `json:"since,omitzero"`
	Restarts    int       `json:"restarts"`
	Enabled     bool      `json:"enabled"`
	UpdateAdded bool      `json:"update_added"`
	Error       string    `json:"error,omitempty"`
	PID         int       `json:"pid,omitempty"`
}

func (m *ServiceManager) saveRecords(recs serviceRecords) {
	if err := saveServiceRecords(m.basePath, recs); err != nil {
		m.logger.Error("writing services.json", "err", err)
	}
}

// uninstalled stops a service, removes its log and pid file and its record:
// what Disable does for a module that is no longer on disk.
func (m *ServiceManager) uninstalled(id string) {
	m.Stop(id)
	m.forget(id)
	// The service is gone, so are its log and pid file. os.Remove deletes a
	// symlink itself, never what it points at.
	for _, p := range []string{m.logPath(id), m.pidPath(id)} {
		if p != "" {
			os.Remove(p)
		}
	}
	m.recMu.Lock()
	defer m.recMu.Unlock()
	recs, err := loadServiceRecords(m.basePath)
	if err != nil {
		m.logger.Error("services.json unreadable; record not removed", "id", id, "err", err)
		return
	}
	if _, ok := recs[id]; ok {
		delete(recs, id)
		m.saveRecords(recs)
	}
}

// errNoService is returned for an id whose module declares no service.
var errNoService = errors.New("no such service")

// Enable records a service on and starts it.
func (m *ServiceManager) Enable(id string) error {
	if m == nil {
		return errNoService
	}
	defer m.lockID(id)()
	d := scanServices(m.basePath)[id]
	if d == nil {
		return fmt.Errorf("%s: %w", id, errNoService)
	}
	if d.Err != nil {
		return d.Err
	}
	if err := m.setRecord(id, serviceRecord{Enabled: true, Dir: d.ModuleDir, Exec: d.ExecAbs}); err != nil {
		return err
	}
	// Start replaces a finished run, which clears "failed" and "exited"; a
	// running service is left as it is.
	return m.Start(id)
}

// Disable records a service off and stops it. For a module no longer on disk
// it removes the record instead.
func (m *ServiceManager) Disable(id string) error {
	if m == nil {
		return errNoService
	}
	defer m.lockID(id)()
	if scanServices(m.basePath)[id] == nil {
		if recs, _ := m.records(); !hasKey(recs, id) {
			return fmt.Errorf("%s: %w", id, errNoService)
		}
		// The module is gone from disk: switching it off is removing it.
		m.uninstalled(id)
		return nil
	}
	if err := m.setRecord(id, serviceRecord{Enabled: false}); err != nil {
		return err
	}
	m.Stop(id)
	return nil
}

// Restart stops and starts an enabled service. It is how a failed service is
// tried again.
func (m *ServiceManager) Restart(id string) error {
	if m == nil {
		return errNoService
	}
	defer m.lockID(id)()
	d := scanServices(m.basePath)[id]
	if d == nil {
		return fmt.Errorf("%s: %w", id, errNoService)
	}
	if recs, _ := m.records(); !recs[id].enabledFor(d) {
		return fmt.Errorf("%s: the service is not enabled", id)
	}
	m.Stop(id)
	return m.Start(id)
}

func (m *ServiceManager) setRecord(id string, rec serviceRecord) error {
	m.recMu.Lock()
	defer m.recMu.Unlock()
	recs, err := loadServiceRecords(m.basePath)
	if err != nil {
		return err
	}
	recs[id] = rec
	return saveServiceRecords(m.basePath, recs)
}

// records reads services.json for a read-only view. An unreadable file gives
// an empty set and the error, which the pages show.
func (m *ServiceManager) records() (serviceRecords, error) {
	recs, err := loadServiceRecords(m.basePath)
	if err != nil {
		return serviceRecords{}, err
	}
	return recs, nil
}

// List returns every service: declared by an installed module, or recorded
// for a module that is no longer on disk. Sorted by id. A supervised service
// whose module has gone is stopped here; this is how "removed by other means"
// is noticed, since nothing rescans in the background.
func (m *ServiceManager) List() []ServiceInfo {
	if m == nil {
		return nil
	}
	decls := scanServices(m.basePath)
	recs, recErr := m.records()
	ids := map[string]bool{}
	for id := range decls {
		ids[id] = true
	}
	for id := range recs {
		ids[id] = true
	}
	out := make([]ServiceInfo, 0, len(ids))
	for id := range ids {
		out = append(out, m.info(id, decls[id], recs, recErr))
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}

// Info returns one service. ok is false when the module declares none and
// nothing is recorded for it.
func (m *ServiceManager) Info(id string) (ServiceInfo, bool) {
	if m == nil {
		return ServiceInfo{}, false
	}
	d := scanServices(m.basePath)[id]
	recs, recErr := m.records()
	if _, ok := recs[id]; d == nil && !ok {
		return ServiceInfo{}, false
	}
	return m.info(id, d, recs, recErr), true
}

func hasKey(recs serviceRecords, id string) bool {
	_, ok := recs[id]
	return ok
}

func (m *ServiceManager) info(id string, d *serviceDecl, recs serviceRecords, recErr error) ServiceInfo {
	rec, hasRec := recs[id]
	info := ServiceInfo{ID: id, Name: id, Enabled: rec.enabledFor(d), UpdateAdded: rec.UpdateAdded}
	if d != nil && d.Name != "" {
		info.Name = d.Name
	}
	rt, hasRT := m.runtimeStatus(id)
	sup := m.isSupervised(id)
	if hasRT {
		info.Restarts = rt.Restarts
	}
	switch {
	case d == nil:
		info.State = svcMissing
		info.Error = "the module is no longer installed"
		if sup {
			go func() {
				defer m.lockID(id)()
				m.Stop(id)
			}()
		}
	case d.Err != nil:
		info.State, info.Error = svcInvalid, d.Err.Error()
	case sup:
		info.State, info.Since, info.PID, info.Error = rt.State, rt.Since, rt.PID, rt.Error
	case !hasRec:
		info.State = svcNotEnabled
	case rec.Enabled && !rec.enabledFor(d):
		info.State = svcNotEnabled
		info.Error = "the module's folder or service script changed since the service was enabled; enable it again to run it"
	case !rec.Enabled && rec.UpdateAdded:
		info.State = svcUpdateAdd
	case !rec.Enabled:
		info.State = svcStopped
	case hasRT:
		info.State, info.Since, info.Error = rt.State, rt.Since, rt.Error
	default:
		info.State = svcStopped
	}
	if recErr != nil && info.Error == "" {
		info.Error = "services.json is unreadable, so services were neither started nor stopped: " + recErr.Error()
	}
	return info
}
