package middleware

import (
	"net"
	"net/http"
	"strings"
)

// OwnHostOnly answers a request from the network only when its Host names
// this device. The manager has no sign-in, so without this a DNS-rebinding
// page (a name the attacker controls, resolving to the Move) could drive the
// manager through any browser on the network: to that browser the page and
// the manager are one origin, so the CSRF token and the remote UI's origin
// check both pass.
//
// Accepted: localhost, a loopback address, one of the device's own interface
// addresses, and any single-label name under .local. A .local name resolves
// over multicast DNS on the local network only, so a page on the internet
// cannot point one at the Move; accepting every such name keeps a renamed
// device reachable (two Moves on one network become move.local and
// move-2.local). Anything else gets 421. A connection from the device itself
// is never refused.
func OwnHostOnly(next http.Handler) http.Handler {
	return ownHostOnly(next, deviceIPs)
}

func ownHostOnly(next http.Handler, interfaceIPs func() []net.IP) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !fromDevice(r) && !ownHostName(r.Host, interfaceIPs) {
			http.Error(w, "This address is not this Move. Use move.local or its IP address.",
				http.StatusMisdirectedRequest)
			return
		}
		next.ServeHTTP(w, r)
	})
}

// fromDevice is true for a connection from the device itself. Only the socket
// address counts: the manager is not behind a proxy, so a forwarded header is
// just something a client typed.
func fromDevice(r *http.Request) bool {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		return false
	}
	ip := net.ParseIP(host)
	return ip != nil && ip.IsLoopback()
}

func ownHostName(hostport string, interfaceIPs func() []net.IP) bool {
	host := hostport
	if h, _, err := net.SplitHostPort(hostport); err == nil {
		host = h
	}
	host = strings.TrimSuffix(strings.ToLower(strings.Trim(host, "[]")), ".")
	if host == "localhost" {
		return true
	}
	if label, ok := strings.CutSuffix(host, ".local"); ok {
		return label != "" && !strings.Contains(label, ".")
	}
	ip := net.ParseIP(host)
	if ip == nil {
		return false
	}
	if ip.IsLoopback() {
		return true
	}
	for _, own := range interfaceIPs() {
		if own.Equal(ip) {
			return true
		}
	}
	return false
}

// deviceIPs is every address on this device's interfaces.
func deviceIPs() []net.IP {
	addrs, err := net.InterfaceAddrs()
	if err != nil {
		return nil
	}
	var ips []net.IP
	for _, a := range addrs {
		if n, ok := a.(*net.IPNet); ok {
			ips = append(ips, n.IP)
		}
	}
	return ips
}
