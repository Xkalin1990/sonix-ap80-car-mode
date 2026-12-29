// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/tls"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestPath(t *testing.T) {
	for _, p := range []string{"../bad", "/absolute", "music/../../sonix.sh", "a//b", "a/.hidden", "a\\b", "a:foo", "CON", "foo/LPT1.txt", "a trailing ", "file\nname", "sonix/thing"} {
		if p == "sonix/thing" {
			if validDest(p) {
				t.Errorf("unsafe destination %q", p)
			}
			continue
		}
		if safeRel(p) {
			t.Errorf("unsafe filename %q", p)
		}
	}
	for _, p := range []string{"Music/Incoming", "artist/album/01.flac", "Żółć.flac"} {
		if !safeRel(p) {
			t.Errorf("valid path rejected %q", p)
		}
	}
}
func TestHTTPSReceive(t *testing.T) {
	base := t.TempDir()
	state := t.TempDir()
	root, e := os.OpenRoot(base)
	if e != nil {
		t.Fatal(e)
	}
	defer root.Close()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	cert, fp, e := cert()
	if e != nil {
		t.Fatal(e)
	}
	clientCert, clientFP, e := func() (tls.Certificate, string, error) { return generateTestCert() }()
	if e != nil {
		t.Fatal(e)
	}
	r := &receiver{root: root, dest: base, stateDir: state, stop: ctx, pin: "123456", slots: make(chan struct{}, 2), own: info{Alias: "AP80 Pro Max", Version: "2.2", Fingerprint: fp, Protocol: "https", Port: port}}
	srv := httptest.NewUnstartedServer(r.handler())
	srv.TLS = &tls.Config{Certificates: []tls.Certificate{cert}, ClientAuth: tls.RequestClientCert, MinVersion: tls.VersionTLS12}
	srv.StartTLS()
	defer srv.Close()
	client := &http.Client{Transport: &http.Transport{TLSClientConfig: &tls.Config{InsecureSkipVerify: true, Certificates: []tls.Certificate{clientCert}}}, Timeout: 10 * time.Second}
	defer client.CloseIdleConnections()
	post := func(endpoint string, body []byte) (int, []byte) {
		resp, err := client.Post(srv.URL+"/api/localsend/v2/"+endpoint, "application/json", bytes.NewReader(body))
		if err != nil {
			t.Errorf("POST %s failed: %v", endpoint, err)
			return 0, nil
		}
		defer resp.Body.Close()
		b, _ := io.ReadAll(resp.Body)
		return resp.StatusCode, b
	}
	data := bytes.Repeat([]byte("synthetic test fixture"), 4096)
	sum := sha256.Sum256(data)
	meta := func(name string, sha string) []byte {
		b, _ := json.Marshal(prepare{Info: info{Alias: "Sender", Fingerprint: clientFP}, Files: map[string]fileMeta{"f": {ID: "f", Name: name, Size: int64(len(data)), SHA: sha}}})
		return b
	}
	if code, _ := post("prepare-upload", meta("album/a.flac", "")); code != 401 {
		t.Fatalf("PIN: %d", code)
	}
	if code, _ := post("prepare-upload?pin=123456", meta("../escape", "")); code != 400 {
		t.Fatalf("traversal: %d", code)
	}
	if e = os.Mkdir(filepath.Join(base, "album"), 0755); e != nil {
		t.Fatal(e)
	}
	if e = os.WriteFile(filepath.Join(base, "album/a.flac"), []byte("original"), 0644); e != nil {
		t.Fatal(e)
	}
	type ticket struct {
		SessionID string            `json:"sessionId"`
		Files     map[string]string `json:"files"`
	}
	prepareAndDecide := func(name, sha, decision string) (int, ticket) {
		t.Helper()
		ch := make(chan struct {
			code int
			b    []byte
		}, 1)
		go func() {
			c, b := post("prepare-upload?pin=123456", meta(name, sha))
			ch <- struct {
				code int
				b    []byte
			}{c, b}
		}()
		deadline := time.Now().Add(5 * time.Second)
		for {
			b, _ := os.ReadFile(filepath.Join(state, "status"))
			lines := strings.Split(string(b), "\n")
			if len(lines) > 1 && lines[0] == "pending" {
				if e := os.WriteFile(filepath.Join(state, "decision"), []byte(lines[1]+" "+decision+"\n"), 0600); e != nil {
					t.Fatal(e)
				}
				break
			}
			if time.Now().After(deadline) {
				t.Fatal("no pending approval")
			}
			time.Sleep(20 * time.Millisecond)
		}
		v := <-ch
		var out ticket
		_ = json.Unmarshal(v.b, &out)
		return v.code, out
	}
	if code, _ := prepareAndDecide("album/no.flac", "", "reject"); code != 403 {
		t.Fatalf("reject: %d", code)
	}
	code, tok := prepareAndDecide("album/a.flac", hex.EncodeToString(sum[:]), "accept")
	if code != 200 {
		t.Fatalf("prepare: %d", code)
	}
	uploadURL := "upload?sessionId=" + url.QueryEscape(tok.SessionID) + "&fileId=f&token=" + url.QueryEscape(tok.Files["f"])
	if code, _ := post("upload?sessionId="+tok.SessionID+"&fileId=f&token=wrong", data); code != 403 {
		t.Fatalf("bad token: %d", code)
	}
	if code, _ := post(uploadURL, data); code != 200 {
		t.Fatalf("upload: %d", code)
	}
	orig, _ := os.ReadFile(filepath.Join(base, "album/a.flac"))
	if string(orig) != "original" {
		t.Fatal("overwritten")
	}
	got, e := os.ReadFile(filepath.Join(base, "album/a (1).flac"))
	if e != nil || !bytes.Equal(got, data) {
		t.Fatal("file mismatch", e)
	}
	code, tok = prepareAndDecide("album/b.flac", strings.Repeat("0", 64), "accept")
	if code != 200 {
		t.Fatalf("prepare checksum: %d", code)
	}
	if code, _ := post(fmt.Sprintf("upload?sessionId=%s&fileId=f&token=%s", tok.SessionID, tok.Files["f"]), data); code != 422 {
		t.Fatalf("checksum: %d", code)
	}
	if _, e = os.Stat(filepath.Join(base, "album/b.flac")); !os.IsNotExist(e) {
		t.Fatal("bad file remained")
	}
	if matches, _ := filepath.Glob(filepath.Join(base, "album/.sonix-receive*")); len(matches) > 0 {
		t.Fatal("partial remained")
	}
}
func generateTestCert() (tls.Certificate, string, error) { return cert() }
