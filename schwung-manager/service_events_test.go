// The services.json rules this manager applies (upstream #749's design
// table), adapted: this manager installs no modules, so the rows about
// install, update and uninstall belong to stock's manager and are not tested
// here. What is tested is what a dAVEBOx session can do: find, switch,
// notice a module removed by hand, and leave running services alone.
package main

import (
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

func svcTestLogger() *slog.Logger { return slog.New(slog.NewTextHandler(io.Discard, nil)) }

const heartbeatScript = "#!/bin/sh\necho run >> runs.txt\nwhile true; do sleep 0.05; done\n"

// newServicesApp is an App laid out as on the device: its own install dir
// (-base) and the stock Schwung install the services live in (-services-base),
// two different folders.
func newServicesApp(t *testing.T) *App {
	t.Helper()
	root := t.TempDir()
	own := filepath.Join(root, "daveboxSA")
	stock := filepath.Join(root, "schwung")
	for _, d := range []string{own, stock} {
		if err := os.MkdirAll(d, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	app := &App{basePath: own, logger: svcTestLogger()}
	app.services = newTrackedServiceManager(t, stock)
	app.services.stopTimeout = 500 * time.Millisecond
	return app
}

// svcBase is where the app's services live (the stock install).
func svcBase(app *App) string { return app.services.basePath }

func recordOf(t *testing.T, app *App, id string) (serviceRecord, bool) {
	t.Helper()
	recs, err := loadServiceRecords(svcBase(app))
	if err != nil {
		t.Fatal(err)
	}
	r, ok := recs[id]
	return r, ok
}

func serviceState(app *App, id string) string {
	info, _ := app.services.Info(id)
	return info.State
}

func waitState(t *testing.T, app *App, id, want string) {
	t.Helper()
	waitUntil(t, id+" "+want, 5*time.Second, func() bool { return serviceState(app, id) == want })
}

// Row 4: a module with a service and no record (copied in by hand) is found
// but never started, at manager start or on listing.
func TestServiceFoundOnDiskIsNotEnabled(t *testing.T) {
	app := newServicesApp(t)
	dir := plantServiceModule(t, svcBase(app), "utilities", "sideload", `{"exec":"service.sh"}`, heartbeatScript)

	app.services.StartAll()
	list := app.services.List()
	if len(list) != 1 || list[0].ID != "sideload" || list[0].State != svcNotEnabled {
		t.Fatalf("list = %+v, want sideload not enabled", list)
	}
	time.Sleep(150 * time.Millisecond)
	if _, err := os.Stat(filepath.Join(dir, "runs.txt")); err == nil {
		t.Fatal("a service with no record was started")
	}
	if _, ok := recordOf(t, app, "sideload"); ok {
		t.Fatal("listing wrote a record")
	}
}

// Rows 5 and 6: disable stops it and it stays off across a manager restart;
// enable records it on and starts it.
func TestServiceDisableAndEnable(t *testing.T) {
	app := newServicesApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "toggle", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("toggle"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "toggle", svcRunning)
	info, _ := app.services.Info("toggle")

	if err := app.services.Disable("toggle"); err != nil {
		t.Fatal(err)
	}
	if got := serviceState(app, "toggle"); got != svcStopped {
		t.Fatalf("state = %q, want stopped", got)
	}
	if processAlive(info.PID) {
		t.Fatal("process still running after disable")
	}

	// A new manager (a reboot) does not start it.
	next := newTrackedServiceManager(t, svcBase(app))
	next.StartAll()
	time.Sleep(150 * time.Millisecond)
	if next.isSupervised("toggle") {
		t.Fatal("a disabled service started at manager start")
	}

	if err := app.services.Enable("toggle"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "toggle", svcRunning)
}

// Row 8: a module removed from disk by other means is stopped when the
// manager notices (on listing), and its record is kept.
func TestServiceModuleRemovedByHandIsStoppedRecordKept(t *testing.T) {
	app := newServicesApp(t)
	dir := plantServiceModule(t, svcBase(app), "utilities", "gone", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("gone"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "gone", svcRunning)
	info, _ := app.services.Info("gone")

	if err := os.RemoveAll(dir); err != nil {
		t.Fatal(err)
	}
	list := app.services.List()
	if len(list) != 1 || list[0].State != svcMissing {
		t.Fatalf("list = %+v, want gone missing", list)
	}
	waitUntil(t, "stopped", 5*time.Second, func() bool { return !processAlive(info.PID) })
	if rec, ok := recordOf(t, app, "gone"); !ok || !rec.Enabled {
		t.Fatalf("record = %+v (present %v); it must be kept", rec, ok)
	}
}

// The record of a module removed by hand stays until the user removes it:
// Disable on a missing module removes the record.
func TestServiceDisableForgetsMissingModule(t *testing.T) {
	app := newServicesApp(t)
	dir := plantServiceModule(t, svcBase(app), "utilities", "gone", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("gone"); err != nil {
		t.Fatal(err)
	}
	waitState(t, app, "gone", svcRunning)
	os.RemoveAll(dir)
	if err := app.services.Disable("gone"); err != nil {
		t.Fatal(err)
	}
	if _, ok := recordOf(t, app, "gone"); ok {
		t.Fatal("record kept after the user removed it")
	}
	if len(app.services.List()) != 0 {
		t.Fatalf("list = %+v", app.services.List())
	}
}

// An unreadable services.json at manager start leaves running services
// alone, starts nothing, and says so.
func TestServiceCorruptRecordsLeaveRunningServicesAlone(t *testing.T) {
	app := newServicesApp(t)
	m := app.services
	keep := plantServiceModule(t, svcBase(app), "utilities", "keepme", `{"exec":"service.sh"}`,
		"#!/bin/sh\nwhile true; do sleep 0.05; done\n")
	other := plantServiceModule(t, svcBase(app), "utilities", "other", `{"exec":"service.sh"}`, heartbeatScript)
	old := startDetachedService(t, svcBase(app), "keepme", filepath.Join(keep, "service.sh"))
	if err := os.WriteFile(serviceRecordsPath(svcBase(app)), []byte("{not json"), 0o644); err != nil {
		t.Fatal(err)
	}
	m.StartAll()
	time.Sleep(700 * time.Millisecond)
	if !processAlive(old.Process.Pid) {
		t.Fatal("an unreadable services.json stopped a running service")
	}
	if _, err := os.Stat(filepath.Join(other, "runs.txt")); err == nil {
		t.Fatal("a service was started without readable records")
	}
	for _, info := range m.List() {
		if !strings.Contains(info.Error, "services.json") {
			t.Errorf("%s: error %q does not mention services.json", info.ID, info.Error)
		}
	}
}

// Enable and Disable racing each other end with the record and the process
// agreeing.
func TestServiceEnableDisableRaceAgrees(t *testing.T) {
	app := newServicesApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "racy", `{"exec":"service.sh"}`, heartbeatScript)
	for i := 0; i < 20; i++ {
		var wg sync.WaitGroup
		wg.Add(2)
		go func() { defer wg.Done(); app.services.Enable("racy") }()
		go func() { defer wg.Done(); app.services.Disable("racy") }()
		wg.Wait()
		rec, _ := recordOf(t, app, "racy")
		if sup := app.services.isSupervised("racy"); sup != rec.Enabled {
			t.Fatalf("round %d: record enabled=%v but supervised=%v", i, rec.Enabled, sup)
		}
	}
}

// Adapted from upstream's TestServiceRefusedAtInstallGetsNoRecord (this
// manager installs nothing): a refused service (here an id that is no use as
// a file name) cannot be enabled, gets no record and no log or pid file.
func TestServiceRefusedGetsNoRecord(t *testing.T) {
	app := newServicesApp(t)
	plantServiceModule(t, svcBase(app), "utilities", "Bad.ID", `{"exec":"service.sh"}`, heartbeatScript)
	if err := app.services.Enable("Bad.ID"); err == nil {
		t.Fatal("a refused service was enabled")
	}
	if _, ok := recordOf(t, app, "Bad.ID"); ok {
		t.Fatal("a refused service got a record")
	}
	if entries, _ := os.ReadDir(filepath.Join(svcBase(app), "services")); len(entries) != 0 {
		t.Fatalf("files written for a refused service: %v", entries)
	}
}

// The hand-over a dAVEBOx session makes, twice: stock's manager has a service
// running, a session kills that manager and starts this one, which adopts the
// service; the session ends and stock's manager comes back and adopts it
// again. One process the whole way (no second copy), its pid file and log
// where both managers look, its record untouched. Both managers here are the
// same code over the same folder, as on the device.
func TestServiceHandOverBetweenManagers(t *testing.T) {
	app := newServicesApp(t) // the session's manager, -base elsewhere
	base := svcBase(app)
	dir := plantServiceModule(t, base, "tools", "handover", `{"exec":"service.sh"}`, heartbeatScript)
	runs := filepath.Join(dir, "runs.txt")

	stock := newTrackedServiceManager(t, base)
	if err := stock.Enable("handover"); err != nil {
		t.Fatal(err)
	}
	waitUntil(t, "stock running", 5*time.Second, func() bool { return stock.stateOf("handover") == svcRunning })
	st, _ := stock.runtimeStatus("handover")
	pid := st.PID
	recBefore, _ := os.ReadFile(serviceRecordsPath(base))
	stock.Detach() // the launcher's sweep ends stock's manager

	app.services.StartAll()
	waitUntil(t, "session adopted", 5*time.Second, func() bool { return serviceState(app, "handover") == svcRunning })
	if info, _ := app.services.Info("handover"); info.PID != pid || !info.Enabled {
		t.Fatalf("session manager shows %+v, want the running pid %d, enabled", info, pid)
	}
	app.services.Detach() // the session ends

	back := newTrackedServiceManager(t, base)
	back.StartAll()
	waitUntil(t, "stock adopted back", 5*time.Second, func() bool { return back.stateOf("handover") == svcRunning })
	if st, _ := back.runtimeStatus("handover"); st.PID != pid {
		t.Fatalf("stock adopted pid %d, want %d", st.PID, pid)
	}
	time.Sleep(200 * time.Millisecond)
	if n := countLines(runs); n != 1 {
		t.Fatalf("the service was started %d times, want once", n)
	}
	if !processAlive(pid) {
		t.Fatal("the service died during the hand-over")
	}
	if recAfter, _ := os.ReadFile(serviceRecordsPath(base)); string(recAfter) != string(recBefore) {
		t.Fatalf("services.json changed by adoption:\n%s\nwas\n%s", recAfter, recBefore)
	}
}

// While the session's manager has it, a crash is restarted by the session's
// manager, and stock's manager adopts the NEW process afterwards from the pid
// file the session's manager wrote.
func TestServiceCrashDuringSessionIsRestartedAndHandedBack(t *testing.T) {
	app := newServicesApp(t)
	base := svcBase(app)
	plantServiceModule(t, base, "tools", "crashy", `{"exec":"service.sh"}`, heartbeatScript)
	stock := newTrackedServiceManager(t, base)
	if err := stock.Enable("crashy"); err != nil {
		t.Fatal(err)
	}
	waitUntil(t, "stock running", 5*time.Second, func() bool { return stock.stateOf("crashy") == svcRunning })
	st, _ := stock.runtimeStatus("crashy")
	stock.Detach()

	app.services.pollInterval = 50 * time.Millisecond
	app.services.StartAll()
	waitState(t, app, "crashy", svcRunning)
	killGroup(st.PID, 9)
	var newPID int
	waitUntil(t, "restarted by the session", 5*time.Second, func() bool {
		info, _ := app.services.Info("crashy")
		newPID = info.PID
		return info.State == svcRunning && info.PID != st.PID && info.PID > 1
	})
	app.services.Detach()

	back := newTrackedServiceManager(t, base)
	back.StartAll()
	waitUntil(t, "stock adopted the restarted copy", 5*time.Second, func() bool {
		s, _ := back.runtimeStatus("crashy")
		return s.State == svcRunning && s.PID == newPID
	})
}

// The services root is the stock install, whatever -base says.
func TestServicesBaseIsTheStockInstall(t *testing.T) {
	if defaultServicesBase != "/data/UserData/schwung" {
		t.Fatalf("defaultServicesBase = %q", defaultServicesBase)
	}
	app := newServicesApp(t)
	plantServiceModule(t, app.basePath, "tools", "ownbase", `{"exec":"service.sh"}`, heartbeatScript)
	plantServiceModule(t, svcBase(app), "tools", "stockbase", `{"exec":"service.sh"}`, heartbeatScript)
	list := app.services.List()
	if len(list) != 1 || list[0].ID != "stockbase" {
		t.Fatalf("list = %+v, want only the stock install's service", list)
	}
}
