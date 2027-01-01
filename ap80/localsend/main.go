// SPDX-License-Identifier: GPL-3.0-or-later
// Receiver-only LocalSend v2 service for Sonix. No network service is run
// until the user opens the receiver; all file writes are rooted on the card.
package main

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"math/big"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	port     = 53317
	group    = "224.0.0.167"
	maxFiles = 512
	maxMeta  = 512 * 1024
)

type info struct {
	Alias       string `json:"alias"`
	Version     string `json:"version"`
	DeviceModel string `json:"deviceModel"`
	DeviceType  string `json:"deviceType"`
	Fingerprint string `json:"fingerprint"`
	Port        int    `json:"port"`
	Protocol    string `json:"protocol"`
	Download    bool   `json:"download"`
	Announce    bool   `json:"announce"`
}
type fileMeta struct {
	ID   string `json:"id"`
	Name string `json:"fileName"`
	Size int64  `json:"size"`
	Type string `json:"fileType"`
	SHA  string `json:"sha256"`
}
type prepare struct {
	Info  info                `json:"info"`
	Files map[string]fileMeta `json:"files"`
}
type item struct {
	meta               fileMeta
	token              string
	busy, done, failed bool
	received           int64
}
type session struct {
	id, peer, cert, alias string
	files                 map[string]*item
	total, received       int64
	expires               time.Time
	approved, canceled    bool
	active                int
	ctx                   context.Context
	cancel                context.CancelFunc
}
type receiver struct {
	mu                  sync.Mutex
	own                 info
	root                *os.Root
	dest, stateDir, pin string
	current             *session
	stop                context.Context
	// At most two concurrent writes, on a small device. Completed files stay.
	slots chan struct{}
	// Serialize publication: at most one fallback copy needs extra card space.
	publishMu sync.Mutex
	last      string
}

func nonce() string {
	b := make([]byte, 24)
	if _, err := rand.Read(b); err != nil {
		panic(err)
	}
	return hex.EncodeToString(b)
}
func cleanText(s string) string {
	s = strings.Map(func(r rune) rune {
		if unicode.IsControl(r) {
			return ' '
		}
		return r
	}, s)
	if len(s) > 160 {
		s = s[:160]
		for !utf8.ValidString(s) {
			s = s[:len(s)-1]
		}
	}
	return s
}

// No absolute paths, dot/hidden segments, path traversal, control characters,
// Windows device/invalid characters, nor files that can overwrite the player.
func safeRel(s string) bool {
	if s == "" || len(s) > 512 || !utf8.ValidString(s) || strings.ContainsAny(s, "\\:\x00<>|\"?*") {
		return false
	}
	parts := strings.Split(s, "/")
	if len(parts) > 10 {
		return false
	}
	for _, p := range parts {
		if p == "" || strings.HasPrefix(p, ".") || strings.HasSuffix(p, ".") || strings.HasSuffix(p, " ") || len(p) > 240 || strings.TrimSpace(p) != p {
			return false
		}
		for _, r := range p {
			if unicode.IsControl(r) {
				return false
			}
		}
		base := strings.ToUpper(strings.SplitN(p, ".", 2)[0])
		if base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || (len(base) == 4 && (strings.HasPrefix(base, "COM") || strings.HasPrefix(base, "LPT")) && base[3] >= '1' && base[3] <= '9') {
			return false
		}
	}
	return true
}
func validDest(s string) bool {
	return safeRel(s) && !strings.EqualFold(strings.Split(s, "/")[0], "sonix")
}
func mkdirs(r *os.Root, rel string) error {
	if rel == "." || rel == "" {
		return nil
	}
	var cur string
	for _, p := range strings.Split(rel, "/") {
		cur = path.Join(cur, p)
		st, e := r.Lstat(cur)
		if errors.Is(e, os.ErrNotExist) {
			if e = r.Mkdir(cur, 0755); e != nil && !errors.Is(e, os.ErrExist) {
				return e
			}
			st, e = r.Lstat(cur)
		}
		if e != nil {
			return e
		}
		if !st.IsDir() || st.Mode()&os.ModeSymlink != 0 {
			return fmt.Errorf("not a real directory: %s", cur)
		}
	}
	return nil
}
func cert() (tls.Certificate, string, error) {
	key, e := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if e != nil {
		return tls.Certificate{}, "", e
	}
	serial, e := rand.Int(rand.Reader, new(big.Int).Lsh(big.NewInt(1), 127))
	if e != nil {
		return tls.Certificate{}, "", e
	}
	tmpl := x509.Certificate{SerialNumber: serial, Subject: pkix.Name{CommonName: "Sonix AP80 Pro Max"}, NotBefore: time.Date(2020, 1, 1, 0, 0, 0, 0, time.UTC), NotAfter: time.Date(2099, 1, 1, 0, 0, 0, 0, time.UTC), KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth, x509.ExtKeyUsageClientAuth}}
	der, e := x509.CreateCertificate(rand.Reader, &tmpl, &tmpl, &key.PublicKey, key)
	if e != nil {
		return tls.Certificate{}, "", e
	}
	sum := sha256.Sum256(der)
	return tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}, strings.ToUpper(hex.EncodeToString(sum[:])), nil
}
func peerIP(r *http.Request) string { h, _, _ := net.SplitHostPort(r.RemoteAddr); return h }
func peerCert(r *http.Request) string {
	if r.TLS == nil || len(r.TLS.PeerCertificates) == 0 {
		return ""
	}
	s := sha256.Sum256(r.TLS.PeerCertificates[0].Raw)
	return strings.ToUpper(hex.EncodeToString(s[:]))
}
func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(v)
}
func readJSON(w http.ResponseWriter, r *http.Request, v any) error {
	r.Body = http.MaxBytesReader(w, r.Body, maxMeta)
	_ = http.NewResponseController(w).SetReadDeadline(time.Now().Add(30 * time.Second))
	defer http.NewResponseController(w).SetReadDeadline(time.Time{})
	d := json.NewDecoder(r.Body)
	if e := d.Decode(v); e != nil {
		return e
	}
	if e := d.Decode(new(any)); e != io.EOF {
		return errors.New("unexpected trailing JSON")
	}
	return nil
}
func (s *receiver) statusLocked() {
	state, id, alias := "ready", "", ""
	var got, total int64
	if q := s.current; q != nil {
		id, alias, got, total = q.id, q.alias, q.received, q.total
		if q.canceled {
			state = "canceled"
		} else if !q.approved {
			state = "pending"
		} else {
			state = "receiving"
			if q.active == 0 && q.hasFailure() {
				state = "retrying"
			}
		}
	} else if s.last != "" {
		state = s.last
	}
	// Atomic status publication, private state directory. Never use card IPC.
	b := fmt.Sprintf("%s\n%s\n%s\n%s\n%d\n%d\n", state, id, s.pin, cleanText(alias), got, total)
	tmp := filepath.Join(s.stateDir, "status.tmp")
	if os.WriteFile(tmp, []byte(b), 0600) == nil {
		_ = os.Rename(tmp, filepath.Join(s.stateDir, "status"))
	}
}
func (s *receiver) status() { s.mu.Lock(); defer s.mu.Unlock(); s.statusLocked() }
func (q *session) hasFailure() bool {
	for _, f := range q.files {
		if f.failed {
			return true
		}
	}
	return false
}

func (s *receiver) expire() {
	s.mu.Lock()
	defer s.mu.Unlock()
	if q := s.current; q != nil && time.Now().After(q.expires) && q.active == 0 {
		q.cancel()
		s.current = nil
		if q.approved {
			s.last = "failed"
		} else {
			s.last = "ready"
		}
	}
	s.statusLocked()
}
func (s *receiver) approve(w http.ResponseWriter, r *http.Request) {
	if s.pin != "" && subtle.ConstantTimeCompare([]byte(r.URL.Query().Get("pin")), []byte(s.pin)) != 1 {
		http.Error(w, "PIN required", 401)
		return
	}
	var p prepare
	if readJSON(w, r, &p) != nil || len(p.Files) == 0 || len(p.Files) > maxFiles {
		http.Error(w, "Invalid metadata", 400)
		return
	}
	fingerprint := peerCert(r)
	if fingerprint != "" && strings.HasPrefix(p.Info.Version, "2.2") && p.Info.Fingerprint != "" && !strings.EqualFold(fingerprint, p.Info.Fingerprint) {
		http.Error(w, "Peer fingerprint mismatch", 403)
		return
	}
	q := &session{id: nonce(), peer: peerIP(r), cert: fingerprint, alias: cleanText(p.Info.Alias), files: make(map[string]*item), expires: time.Now().Add(2 * time.Minute)}
	for id, f := range p.Files {
		if len(id) == 0 || len(id) > 128 || (f.ID != "" && f.ID != id) || !safeRel(f.Name) || f.Size < 0 || f.Size > 1<<40 || q.total > (1<<42)-f.Size {
			http.Error(w, "Invalid path or size", 400)
			return
		}
		if f.SHA != "" {
			b, e := hex.DecodeString(f.SHA)
			if e != nil || len(b) != 32 {
				http.Error(w, "Invalid SHA-256", 400)
				return
			}
		}
		q.total += f.Size
		q.files[id] = &item{meta: f, token: nonce()}
	}
	var largest int64
	for _, f := range q.files {
		if f.meta.Size > largest {
			largest = f.meta.Size
		}
	}
	var free syscall.Statfs_t
	if e := syscall.Statfs(s.dest, &free); e != nil || uint64(q.total+largest) > uint64(free.Bavail)*uint64(free.Bsize) {
		http.Error(w, "Not enough SD storage", 500)
		return
	}
	s.mu.Lock()
	if old := s.current; old != nil {
		// A failed idle batch may be replaced by a freshly approved request
		// from the same peer; never displace a healthy or active transfer.
		if old.active != 0 || !old.hasFailure() || old.peer != q.peer || old.cert != q.cert {
			s.mu.Unlock()
			http.Error(w, "Busy", 409)
			return
		}
		old.cancel()
	}
	q.ctx, q.cancel = context.WithCancel(s.stop)
	s.current = q
	s.last = ""
	s.statusLocked()
	s.mu.Unlock()
	ticker := time.NewTicker(200 * time.Millisecond)
	defer ticker.Stop()
	timeout := time.NewTimer(90 * time.Second)
	defer timeout.Stop()
	fail := func() {
		s.mu.Lock()
		if s.current == q {
			q.cancel()
			s.current = nil
			s.last = "ready"
			s.statusLocked()
		}
		s.mu.Unlock()
	}
	for {
		select {
		case <-r.Context().Done():
			fail()
			return
		case <-s.stop.Done():
			fail()
			return
		case <-timeout.C:
			fail()
			http.Error(w, "Approval timed out", 403)
			return
		case <-ticker.C:
			s.mu.Lock()
			dead := s.current != q || q.canceled
			s.mu.Unlock()
			if dead {
				fail()
				http.Error(w, "Canceled", 403)
				return
			}
			b, e := os.ReadFile(filepath.Join(s.stateDir, "decision"))
			if e != nil {
				continue
			}
			_ = os.Remove(filepath.Join(s.stateDir, "decision"))
			if string(b) == q.id+" reject\n" {
				fail()
				http.Error(w, "Rejected", 403)
				return
			}
			if string(b) != q.id+" accept\n" {
				continue
			}
			s.mu.Lock()
			if s.current != q || q.canceled {
				s.mu.Unlock()
				http.Error(w, "Canceled", 403)
				return
			}
			q.approved = true
			q.expires = time.Now().Add(10 * time.Minute)
			s.statusLocked()
			s.mu.Unlock()
			toks := make(map[string]string)
			for k, f := range q.files {
				toks[k] = f.token
			}
			writeJSON(w, map[string]any{"sessionId": q.id, "files": toks})
			return
		}
	}
}
func matches(q *session, r *http.Request) bool {
	return q != nil && q.id == r.URL.Query().Get("sessionId") && q.peer == peerIP(r) && q.cert == peerCert(r)
}
func (s *receiver) upload(w http.ResponseWriter, r *http.Request) {
	s.mu.Lock()
	q := s.current
	if !matches(q, r) || !q.approved || q.canceled {
		s.mu.Unlock()
		http.Error(w, "Invalid session", 403)
		return
	}
	f := q.files[r.URL.Query().Get("fileId")]
	if f == nil || subtle.ConstantTimeCompare([]byte(f.token), []byte(r.URL.Query().Get("token"))) != 1 || f.done || f.busy {
		s.mu.Unlock()
		http.Error(w, "Invalid file token", 403)
		return
	}
	if r.ContentLength >= 0 && r.ContentLength != f.meta.Size {
		s.mu.Unlock()
		http.Error(w, "Incorrect length", 400)
		return
	}
	f.busy = true
	q.active++
	q.expires = time.Now().Add(10 * time.Minute)
	s.mu.Unlock()
	select {
	case s.slots <- struct{}{}:
	case <-r.Context().Done():
		s.finish(q, f, false)
		return
	case <-q.ctx.Done():
		s.finish(q, f, false)
		return
	}
	defer func() { <-s.slots }()
	ok := false
	defer func() { s.finish(q, f, ok) }()
	// A sender cancel must unblock a stalled socket promptly, even when
	// no bytes have arrived. Stop the callback before returning the socket.
	controller := http.NewResponseController(w)
	readEnded := make(chan struct{})
	stopRead := context.AfterFunc(q.ctx, func() {
		_ = controller.SetReadDeadline(time.Now())
		close(readEnded)
	})
	defer func() {
		if !stopRead() {
			<-readEnded
		}
	}()
	if q.ctx.Err() != nil || r.Context().Err() != nil {
		http.Error(w, "Canceled", 403)
		return
	}
	if e := mkdirs(s.root, path.Dir(f.meta.Name)); e != nil {
		http.Error(w, "Cannot create folder", 500)
		return
	}
	// Stream into a uniquely named hidden partial. Never touch existing files.
	// Use an exclusive final create on FAT/exFAT too (hard links / renameat2
	// aren't universally available on this device).
	tmp := path.Join(path.Dir(f.meta.Name), ".sonix-receive-"+nonce()+".part")
	dst, e := s.root.OpenFile(tmp, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if e != nil {
		http.Error(w, "Cannot create partial", 500)
		return
	}
	defer s.root.Remove(tmp)
	hash := sha256.New()
	buf := make([]byte, 32*1024)
	var count int64
	for count < f.meta.Size {
		s.mu.Lock()
		canceled := q.canceled
		s.mu.Unlock()
		if canceled || s.stop.Err() != nil || r.Context().Err() != nil {
			dst.Close()
			http.Error(w, "Canceled", 403)
			return
		}
		if remain := f.meta.Size - count; remain < int64(len(buf)) {
			buf = buf[:int(remain)]
		}
		_ = controller.SetReadDeadline(time.Now().Add(90 * time.Second))
		if q.ctx.Err() != nil {
			dst.Close()
			http.Error(w, "Canceled", 403)
			return
		}
		n, er := r.Body.Read(buf)
		if n > 0 {
			if _, e = dst.Write(buf[:n]); e != nil {
				dst.Close()
				http.Error(w, "SD write failed", 500)
				return
			}
			hash.Write(buf[:n])
			count += int64(n)
			s.mu.Lock()
			q.received += int64(n)
			f.received += int64(n)
			q.expires = time.Now().Add(10 * time.Minute)
			s.mu.Unlock()
		}
		if er != nil && (er != io.EOF || count != f.meta.Size) {
			dst.Close()
			http.Error(w, "Incomplete upload", 400)
			return
		}
	}
	var extra [1]byte
	_ = controller.SetReadDeadline(time.Now().Add(5 * time.Second))
	if q.ctx.Err() != nil {
		dst.Close()
		http.Error(w, "Canceled", 403)
		return
	}
	if n, er := r.Body.Read(extra[:]); n != 0 || er != io.EOF {
		dst.Close()
		http.Error(w, "Incorrect length", 400)
		return
	}
	_ = http.NewResponseController(w).SetReadDeadline(time.Time{})
	if e = dst.Sync(); e != nil {
		dst.Close()
		http.Error(w, "SD sync failed", 500)
		return
	}
	if e = dst.Close(); e != nil {
		http.Error(w, "SD close failed", 500)
		return
	}
	if f.meta.SHA != "" && !strings.EqualFold(f.meta.SHA, hex.EncodeToString(hash.Sum(nil))) {
		http.Error(w, "Checksum mismatch", 422)
		return
	}
	// On the AP80's Linux 4.4 kernel, use an atomic no-replace rename
	// when this card filesystem supports it. Old drivers can reject the
	// flag; the exclusive-copy fallback below is deliberately conservative.
	s.publishMu.Lock()
	defer s.publishMu.Unlock()
	name := f.meta.Name
	ext := path.Ext(name)
	stem := strings.TrimSuffix(name, ext)
	for i := 0; i < 1000; i++ {
		if i > 0 {
			name = fmt.Sprintf("%s (%d)%s", stem, i, ext)
		}
		s.mu.Lock()
		canceled := q.canceled
		s.mu.Unlock()
		if canceled || s.stop.Err() != nil || r.Context().Err() != nil {
			http.Error(w, "Canceled", 403)
			return
		}
		er := renameNoReplace(s.root, tmp, name)
		if er == nil {
			ok = true
			w.WriteHeader(http.StatusOK)
			return
		}
		if errors.Is(er, os.ErrExist) {
			continue
		}
		if errors.Is(er, syscall.ENOSYS) || errors.Is(er, syscall.EINVAL) || errors.Is(er, syscall.EOPNOTSUPP) {
			break
		}
		http.Error(w, "Cannot publish file", 500)
		return
	}
	src, e := s.root.Open(tmp)
	if e != nil {
		http.Error(w, "Cannot reopen partial", 500)
		return
	}
	defer src.Close()
	// Preserve duplicate file names by adding a suffix; O_EXCL is the final
	// arbiter, including case-insensitive cards and concurrent uploads.
	name = f.meta.Name
	var final *os.File
	for i := 0; i < 1000; i++ {
		if i > 0 {
			name = fmt.Sprintf("%s (%d)%s", stem, i, ext)
		}
		final, e = s.root.OpenFile(name, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0644)
		if !errors.Is(e, os.ErrExist) {
			break
		}
	}
	if e != nil {
		http.Error(w, "Cannot save file", 500)
		return
	}
	committed := false
	defer func() {
		if !committed {
			final.Close()
			_ = s.root.Remove(name)
		}
	}()
	for {
		s.mu.Lock()
		canceled := q.canceled
		s.mu.Unlock()
		if canceled || s.stop.Err() != nil || r.Context().Err() != nil {
			http.Error(w, "Canceled", 403)
			return
		}
		n, er := src.Read(buf[:cap(buf)])
		if n > 0 {
			if _, e = final.Write(buf[:n]); e != nil {
				http.Error(w, "SD write failed", 500)
				return
			}
		}
		if er == io.EOF {
			break
		}
		if er != nil {
			http.Error(w, "SD read failed", 500)
			return
		}
	}
	if e = final.Sync(); e != nil {
		http.Error(w, "SD sync failed", 500)
		return
	}
	if e = final.Close(); e != nil {
		http.Error(w, "SD close failed", 500)
		return
	}
	committed = true
	ok = true
	w.WriteHeader(http.StatusOK)
}
func (s *receiver) finish(q *session, f *item, ok bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	f.busy = false
	q.active--
	f.done = ok
	if !ok {
		// A dropped/invalid file must not poison an approved batch.
		// Roll back only its uncommitted bytes and allow its token to retry.
		q.received -= f.received
		f.received = 0
	}
	f.failed = !ok
	q.expires = time.Now().Add(10 * time.Minute)
	if q.active == 0 {
		if q.hasFailure() {
			q.expires = time.Now().Add(2 * time.Minute)
		}
		complete := true
		for _, i := range q.files {
			complete = complete && i.done
		}
		if complete || q.canceled {
			q.cancel()
			if complete {
				s.last = "complete"
			} else {
				s.last = "canceled"
			}
			if s.current == q {
				s.current = nil
			}
		}
	}
	s.statusLocked()
}
func (s *receiver) cancel(w http.ResponseWriter, r *http.Request) {
	s.mu.Lock()
	defer s.mu.Unlock()
	q := s.current
	if !matches(q, r) {
		http.Error(w, "Invalid session", 403)
		return
	}
	q.canceled = true
	q.cancel()
	if q.active == 0 {
		s.current = nil
		s.last = "canceled"
	}
	s.statusLocked()
	w.WriteHeader(200)
}
func (s *receiver) handler() http.Handler {
	m := http.NewServeMux()
	m.HandleFunc("GET /api/localsend/v2/info", func(w http.ResponseWriter, r *http.Request) { writeJSON(w, s.own) })
	m.HandleFunc("POST /api/localsend/v2/register", func(w http.ResponseWriter, r *http.Request) {
		var p info
		if readJSON(w, r, &p) != nil {
			http.Error(w, "Invalid metadata", 400)
			return
		}
		writeJSON(w, s.own)
	})
	m.HandleFunc("POST /api/localsend/v2/prepare-upload", s.approve)
	m.HandleFunc("POST /api/localsend/v2/upload", s.upload)
	m.HandleFunc("POST /api/localsend/v2/cancel", s.cancel)
	return m
}
func (s *receiver) discover(ip net.IP) error {
	// Bind discovery to the chosen Wi-Fi interface only.
	var iface *net.Interface
	ifaces, _ := net.Interfaces()
	for _, i := range ifaces {
		addrs, _ := i.Addrs()
		for _, addr := range addrs {
			if n, ok := addr.(*net.IPNet); ok && n.IP.Equal(ip) {
				x := i
				iface = &x
			}
		}
	}
	if iface == nil {
		return errors.New("Wi-Fi interface missing")
	}
	g := &net.UDPAddr{IP: net.ParseIP(group), Port: port}
	listener, e := net.ListenMulticastUDP("udp4", iface, g)
	if e != nil {
		return e
	}
	sender, e := net.DialUDP("udp4", &net.UDPAddr{IP: ip}, g)
	if e != nil {
		listener.Close()
		return e
	}
	announce := func(a bool) { v := s.own; v.Announce = a; b, _ := json.Marshal(v); _, _ = sender.Write(b) }
	announce(true)
	go func() { <-s.stop.Done(); listener.Close(); sender.Close() }()
	go func() {
		ticker := time.NewTicker(10 * time.Second)
		defer ticker.Stop()
		for {
			select {
			case <-s.stop.Done():
				return
			case <-ticker.C:
				announce(true)
			}
		}
	}()
	go func() {
		defer listener.Close()
		b := make([]byte, 8192)
		for {
			n, _, e := listener.ReadFromUDP(b)
			if e != nil {
				return
			}
			var p info
			if json.Unmarshal(b[:n], &p) == nil && p.Announce && p.Fingerprint != s.own.Fingerprint {
				announce(false)
			}
		}
	}()
	return nil
}

// Bound connections and TLS handshakes. Every network listener is Wi-Fi only.
type limitedListener struct {
	net.Listener
	sem  chan struct{}
	done <-chan struct{}
}
type limitedConn struct {
	net.Conn
	once    sync.Once
	release func()
}

func (c *limitedConn) Close() error { c.once.Do(c.release); return c.Conn.Close() }
func (l limitedListener) Accept() (net.Conn, error) {
	select {
	case l.sem <- struct{}{}:
	case <-l.done:
		return nil, net.ErrClosed
	}
	c, e := l.Listener.Accept()
	if e != nil {
		<-l.sem
		return nil, e
	}
	return &limitedConn{Conn: c, release: func() { <-l.sem }}, nil
}
func run() error {
	root := flag.String("root", "", "SD card root")
	dest := flag.String("destination", "Music/Incoming", "relative folder")
	ipc := flag.String("state", "", "private state folder")
	address := flag.String("ip", "", "Wi-Fi IPv4")
	pin := flag.Bool("pin", false, "require random PIN")
	parent := flag.Int("parent", 0, "owning Sonix PID")
	flag.Parse()
	ip := net.ParseIP(*address)
	if ip == nil || ip.To4() == nil || ip.IsUnspecified() || !validDest(*dest) || *root == "" || *ipc == "" {
		return errors.New("missing/invalid root, destination, IP or state")
	}
	card, e := os.OpenRoot(*root)
	if e != nil {
		return e
	}
	defer card.Close()
	if e = mkdirs(card, *dest); e != nil {
		return e
	}
	dir, e := card.OpenRoot(*dest)
	if e != nil {
		return e
	}
	defer dir.Close()
	cert, fp, e := cert()
	if e != nil {
		return e
	}
	ctx, cancel := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer cancel()
	if *parent > 0 {
		// If the parent disappears without giving us a shutdown request, do
		// not leave a root-owned receiver listening in the background.
		go func() {
			t := time.NewTicker(500 * time.Millisecond)
			defer t.Stop()
			for {
				select {
				case <-ctx.Done():
					return
				case <-t.C:
					if os.Getppid() != *parent {
						cancel()
						return
					}
				}
			}
		}()
	}
	s := &receiver{root: dir, dest: filepath.Join(*root, *dest), stateDir: *ipc, stop: ctx, slots: make(chan struct{}, 2), own: info{Alias: "AP80 Pro Max", Version: "2.2", DeviceModel: "Sonix AP80 Pro Max", DeviceType: "headless", Fingerprint: fp, Port: port, Protocol: "https"}}
	if *pin {
		p, e := rand.Int(rand.Reader, big.NewInt(1000000))
		if e != nil {
			return e
		}
		s.pin = fmt.Sprintf("%06d", p.Int64())
	}
	ln, e := net.Listen("tcp4", net.JoinHostPort(ip.String(), fmt.Sprint(port)))
	if e != nil {
		return e
	}
	defer ln.Close()
	// Track handlers so shutdown can close sockets, let uploads remove
	// partials and close card files before the parent unmounts the SD.
	var gate sync.Mutex
	var requests sync.WaitGroup
	stopping := false
	handler := s.handler()
	wrapped := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		gate.Lock()
		if stopping {
			gate.Unlock()
			http.Error(w, "Receiver stopped", 503)
			return
		}
		requests.Add(1)
		gate.Unlock()
		defer requests.Done()
		handler.ServeHTTP(w, r)
	})
	srv := &http.Server{Handler: wrapped, ReadHeaderTimeout: 8 * time.Second, IdleTimeout: 20 * time.Second, MaxHeaderBytes: 16 * 1024, TLSConfig: &tls.Config{Certificates: []tls.Certificate{cert}, MinVersion: tls.VersionTLS12, ClientAuth: tls.RequestClientCert}}
	ll := limitedListener{Listener: ln, sem: make(chan struct{}, 8), done: ctx.Done()}
	if e = s.discover(ip); e != nil {
		log.Printf("multicast unavailable; direct IP discovery may work: %v", e)
	}
	s.status()
	go func() {
		t := time.NewTicker(time.Second)
		defer t.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-t.C:
				s.expire()
			}
		}
	}()
	go func() { <-ctx.Done(); gate.Lock(); stopping = true; gate.Unlock(); _ = srv.Close() }()
	e = srv.ServeTLS(ll, "", "")
	if errors.Is(e, http.ErrServerClosed) {
		gate.Lock()
		stopping = true
		gate.Unlock()
		requests.Wait()
		return nil
	}
	return e
}
func main() {
	if e := run(); e != nil {
		log.Print(e)
		os.Exit(1)
	}
}
