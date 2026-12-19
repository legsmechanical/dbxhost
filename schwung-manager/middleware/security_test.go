package middleware

import (
	"net"
	"net/http"
	"net/http/httptest"
	"testing"
)

// Ported from upstream #747 (without its sign-in, and without its loopback
// CSRF skip: here only the service API skips CSRF from the device).
//
// A page on another port of the same host (Move Manager on 80, a module's
// own server) is same-site, so the browser sends the cookies, and the
// csrf_token cookie is readable by script. State-changing requests must come
// from this exact origin.
func TestCSRFRequiresThisOrigin(t *testing.T) {
	ok := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(200) })
	h := CSRFProtectionWithExemptions(ok, []string{"/ws/"})
	post := func(method, origin, referer string) int {
		req := httptest.NewRequest(method, "http://move.local:7700/files/delete", nil)
		req.RemoteAddr = "192.168.1.50:40000"
		req.AddCookie(&http.Cookie{Name: "csrf_token", Value: "c"})
		req.Header.Set("X-CSRF-Token", "c")
		if origin != "" {
			req.Header.Set("Origin", origin)
		}
		if referer != "" {
			req.Header.Set("Referer", referer)
		}
		rec := httptest.NewRecorder()
		h.ServeHTTP(rec, req)
		return rec.Code
	}
	for _, c := range []struct {
		name, method, origin, referer string
		want                          int
	}{
		{"same origin", "POST", "http://move.local:7700", "", 200},
		{"other port", "POST", "http://move.local", "", 403},
		{"port 80 named", "POST", "http://move.local:80", "", 403},
		{"other host", "POST", "http://evil.example", "", 403},
		{"https", "POST", "https://move.local:7700", "", 403},
		{"null", "POST", "null", "", 403},
		{"referer same origin", "POST", "", "http://move.local:7700/projects", 200},
		{"referer other port", "POST", "", "http://move.local:7720/x", 403},
		{"origin wins over referer", "POST", "http://move.local", "http://move.local:7700/x", 403},
		{"neither (scripts)", "POST", "", "", 200},
		{"PUT other port", "PUT", "http://move.local", "", 403},
		{"DELETE other port", "DELETE", "http://move.local", "", 403},
	} {
		if got := post(c.method, c.origin, c.referer); got != c.want {
			t.Errorf("%s: status %d, want %d", c.name, got, c.want)
		}
	}
}

// The origin rule is no substitute for the token: a same-origin POST without
// one is still refused.
func TestCSRFSameOriginStillNeedsTheToken(t *testing.T) {
	h := CSRFProtectionWithExemptions(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {}), nil)
	req := httptest.NewRequest("POST", "http://move.local:7700/files/delete", nil)
	req.RemoteAddr = "192.168.1.50:40000"
	req.Header.Set("Origin", "http://move.local:7700")
	rec := httptest.NewRecorder()
	h.ServeHTTP(rec, req)
	if rec.Code != 403 {
		t.Errorf("same-origin POST without a token: status %d, want 403", rec.Code)
	}
}

// Under no-referrer browsers send `Origin: null` on the manager's own form
// posts, which the origin check refuses: every form in the manager broke.
func TestSecurityHeadersKeepSameOriginReferrer(t *testing.T) {
	rec := httptest.NewRecorder()
	SecurityHeaders(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {})).
		ServeHTTP(rec, httptest.NewRequest("GET", "/", nil))
	if got := rec.Header().Get("Referrer-Policy"); got != "same-origin" {
		t.Errorf("Referrer-Policy = %q, want same-origin", got)
	}
}

// With no sign-in, only the Host check stops a DNS-rebinding page.
func TestOwnHostOnlyAcceptsOnlyThisDevicesNames(t *testing.T) {
	ips := func() []net.IP {
		return []net.IP{net.ParseIP("192.168.1.30"), net.ParseIP("172.16.254.1"), net.ParseIP("fe80::1")}
	}
	h := ownHostOnly(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(200) }), ips)
	get := func(host, remote string) int {
		req := httptest.NewRequest("GET", "/files/download", nil)
		req.Host = host
		req.RemoteAddr = remote
		rec := httptest.NewRecorder()
		h.ServeHTTP(rec, req)
		return rec.Code
	}
	lan := "192.168.1.50:40000"
	for host, want := range map[string]int{
		"move.local:7700":       200,
		"MOVE.LOCAL":            200,
		"move.local.:7700":      200,
		"move-2.local:7700":     200,
		"localhost:7700":        200,
		"127.0.0.1:7700":        200,
		"192.168.1.30:7700":     200,
		"172.16.254.1":          200,
		"[fe80::1]:7700":        200,
		"attacker.example":      http.StatusMisdirectedRequest,
		"attacker.example:7700": http.StatusMisdirectedRequest,
		"10.9.9.9:7700":         http.StatusMisdirectedRequest,
		"move.local.evil.com":   http.StatusMisdirectedRequest,
		"rebind.attacker.local": http.StatusMisdirectedRequest,
		".local":                http.StatusMisdirectedRequest,
		"move":                  http.StatusMisdirectedRequest,
		"":                      http.StatusMisdirectedRequest,
	} {
		if got := get(host, lan); got != want {
			t.Errorf("Host %q from the network: status %d, want %d", host, got, want)
		}
	}
	// The device itself is never refused, whatever it calls the manager.
	if got := get("attacker.example", "127.0.0.1:40000"); got != 200 {
		t.Errorf("Host attacker.example from the device: status %d, want 200", got)
	}
	if got := get("attacker.example", "[::1]:40000"); got != 200 {
		t.Errorf("Host attacker.example from the device (IPv6): status %d, want 200", got)
	}
}
