package main

import (
	"net/http"
	"net/http/httptest"
	"testing"
)

// The whole chain refuses a DNS-rebinding name before any route answers:
// a file read, a file write that carries a valid token, and the remote UI
// socket, whose origin check alone would pass (Origin and Host are the same
// rebinding name).
func TestBuildHandlerRefusesOtherHostNames(t *testing.T) {
	reached := 0
	mux := http.NewServeMux()
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) { reached++ })
	h := buildHandler(mux, []string{"/data/UserData/"})

	send := func(method, path, host string) int {
		r := httptest.NewRequest(method, path, nil)
		r.Host = host
		r.RemoteAddr = "192.168.1.50:40000"
		r.Header.Set("Origin", "http://"+host)
		r.AddCookie(&http.Cookie{Name: "csrf_token", Value: "tok"})
		r.Header.Set("X-CSRF-Token", "tok")
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		return w.Code
	}
	for _, c := range []struct{ method, path string }{
		{"GET", "/files/download?path=/data/UserData/x"},
		{"POST", "/files/delete"},
		{"GET", "/ws/remote-ui"},
	} {
		if got := send(c.method, c.path, "rebind.attacker.example:7700"); got != http.StatusMisdirectedRequest {
			t.Errorf("%s %s under a rebinding name: %d, want 421", c.method, c.path, got)
		}
	}
	if reached != 0 {
		t.Fatalf("a route answered a rebinding name %d times", reached)
	}
	for _, c := range []struct{ method, path string }{
		{"GET", "/files/download?path=/data/UserData/x"},
		{"POST", "/files/delete"},
		{"GET", "/ws/remote-ui"},
	} {
		if got := send(c.method, c.path, "move.local:7700"); got != http.StatusOK {
			t.Errorf("%s %s under move.local: %d, want 200", c.method, c.path, got)
		}
	}
	if reached != 3 {
		t.Errorf("own name reached the routes %d times, want 3", reached)
	}
}

// The https door for the mirror applies the same Host check.
func TestMirrorTLSHandlerRefusesOtherHostNames(t *testing.T) {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /mirror", func(w http.ResponseWriter, r *http.Request) {})
	h := mirrorTLSHandler(mux)
	for host, want := range map[string]int{
		"rebind.attacker.example:7743": http.StatusMisdirectedRequest,
		"move.local:7743":              http.StatusOK,
	} {
		r := httptest.NewRequest("GET", "/mirror", nil)
		r.Host = host
		r.RemoteAddr = "192.168.1.50:40000"
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		if w.Code != want {
			t.Errorf("mirror under %s: %d, want %d", host, w.Code, want)
		}
	}
}
