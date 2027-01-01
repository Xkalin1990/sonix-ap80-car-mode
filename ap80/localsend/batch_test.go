// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

type batchTicket struct {
	SessionID string            `json:"sessionId"`
	Files     map[string]string `json:"files"`
}

func TestBatchRecovery(t *testing.T) {
	base, state := t.TempDir(), t.TempDir()
	root, err := os.OpenRoot(base)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	r := &receiver{root: root, dest: base, stateDir: state, stop: ctx, slots: make(chan struct{}, 2)}
	srv := httptest.NewTLSServer(r.handler())
	defer srv.Close()
	client := srv.Client()
	client.Timeout = 30 * time.Second
	submit := func(endpoint string, body io.Reader) (int, []byte) {
		q, e := http.NewRequest("POST", srv.URL+"/api/localsend/v2/"+endpoint, body)
		if e != nil {
			t.Error(e)
			return 0, nil
		}
		res, e := client.Do(q)
		if e != nil {
			t.Error(e)
			return 0, nil
		}
		defer res.Body.Close()
		out, e := io.ReadAll(res.Body)
		if e != nil {
			t.Error(e)
		}
		return res.StatusCode, out
	}
	prep := func(files map[string]fileMeta) batchTicket {
		t.Helper()
		b, _ := json.Marshal(prepare{Info: info{Alias: "batch-test"}, Files: files})
		type result struct {
			status int
			data   []byte
		}
		done := make(chan result, 1)
		go func() { c, b := submit("prepare-upload", bytes.NewReader(b)); done <- result{c, b} }()
		until := time.Now().Add(3 * time.Second)
		for {
			raw, _ := os.ReadFile(filepath.Join(state, "status"))
			fields := strings.Split(string(raw), "\n")
			if len(fields) > 1 && fields[0] == "pending" {
				if e := os.WriteFile(filepath.Join(state, "decision"), []byte(fields[1]+" accept\n"), 0600); e != nil {
					t.Fatal(e)
				}
				break
			}
			if time.Now().After(until) {
				t.Fatal("no approval prompt")
			}
			time.Sleep(10 * time.Millisecond)
		}
		out := <-done
		if out.status != 200 {
			t.Fatalf("prepare = %d %s", out.status, out.data)
		}
		var tk batchTicket
		if e := json.Unmarshal(out.data, &tk); e != nil {
			t.Fatal(e)
		}
		return tk
	}
	upload := func(tk batchTicket, id string, body io.Reader) int {
		c, _ := submit(fmt.Sprintf("upload?sessionId=%s&fileId=%s&token=%s", tk.SessionID, id, tk.Files[id]), body)
		return c
	}
	data := bytes.Repeat([]byte("synthetic fixture data\x00"), 1<<18)
	sha := sha256.Sum256(data)
	files := map[string]fileMeta{}
	for i := 0; i < 12; i++ {
		id := fmt.Sprint(i)
		files[id] = fileMeta{ID: id, Name: "test/fixture.bin", Size: int64(len(data)), SHA: hex.EncodeToString(sha[:])}
	}
	tk := prep(files)
	if c := upload(tk, "0", bytes.NewReader(data)); c != 200 {
		t.Fatalf("first file %d", c)
	}
	// Chunked body ends early: old handler cancels the entire batch.
	if c := upload(tk, "1", io.LimitReader(bytes.NewReader(data), 12345)); c != 400 {
		t.Fatalf("partial %d", c)
	}
	r.mu.Lock()
	got := int64(-1)
	if r.current != nil {
		got = r.current.received
	}
	r.mu.Unlock()
	if got != int64(len(data)) {
		t.Fatalf("progress after failure %d want %d", got, len(data))
	}
	var wg sync.WaitGroup
	for i := 2; i < 12; i++ {
		id := fmt.Sprint(i)
		wg.Add(1)
		go func() {
			defer wg.Done()
			if c := upload(tk, id, bytes.NewReader(data)); c != 200 {
				t.Errorf("parallel %s: %d", id, c)
			}
		}()
	}
	wg.Wait()
	if c := upload(tk, "1", bytes.NewReader(data)); c != 200 {
		t.Fatalf("retry %d", c)
	}
	entries, e := os.ReadDir(filepath.Join(base, "test"))
	if e != nil || len(entries) != 12 {
		t.Fatalf("files %d: %v", len(entries), e)
	}
	for _, entry := range entries {
		b, e := os.ReadFile(filepath.Join(base, "test", entry.Name()))
		if e != nil || !bytes.Equal(data, b) {
			t.Fatalf("bad completed file %s", entry.Name())
		}
	}
	// Reject insufficient free space before the on-device approval prompt.
	huge, _ := json.Marshal(prepare{Files: map[string]fileMeta{"huge": {Name: "oversize.bin", Size: 1 << 40}}})
	if c, _ := submit("prepare-upload", bytes.NewReader(huge)); c != 500 {
		t.Fatalf("space preflight=%d", c)
	}
	tk = prep(map[string]fileMeta{"a": {Name: "test/canceled.bin", Size: int64(len(data))}})
	pr, pw := io.Pipe()
	result := make(chan int, 1)
	go func() { result <- upload(tk, "a", pr) }()
	if _, e := pw.Write(data[:65536]); e != nil {
		t.Fatal(e)
	}
	until := time.Now().Add(3 * time.Second)
	for {
		r.mu.Lock()
		got := r.current.received
		r.mu.Unlock()
		if got > 0 {
			break
		}
		if time.Now().After(until) {
			t.Fatal("no progress")
		}
		time.Sleep(10 * time.Millisecond)
	}
	if c, _ := submit("cancel?sessionId="+tk.SessionID, bytes.NewReader(nil)); c != 200 {
		t.Fatalf("cancel %d", c)
	}
	_ = pw.Close()
	select {
	case c := <-result:
		if c == 200 {
			t.Fatal("canceled file accepted")
		}
	case <-time.After(3 * time.Second):
		t.Fatal("cancel did not unblock upload")
	}
	entries, _ = os.ReadDir(filepath.Join(base, "test"))
	if len(entries) != 12 {
		t.Fatalf("partial after cancel: %v", entries)
	}
	tk = prep(map[string]fileMeta{"new": {Name: "new.bin", Size: 1}})
	if c := upload(tk, "new", bytes.NewReader([]byte{7})); c != 200 {
		t.Fatalf("new session %d", c)
	}
}

// Clamp real socket deadlines for deterministic fault injection without
// requiring a 90-second delay in every CI run.
type shortDeadlineWriter struct{ http.ResponseWriter }

func (w shortDeadlineWriter) SetReadDeadline(deadline time.Time) error {
	ceiling := time.Now().Add(250 * time.Millisecond)
	if deadline.After(ceiling) {
		deadline = ceiling
	}
	return http.NewResponseController(w.ResponseWriter).SetReadDeadline(deadline)
}
func TestStalledUploadTimeoutAndExpiry(t *testing.T) {
	base, state := t.TempDir(), t.TempDir()
	root, e := os.OpenRoot(base)
	if e != nil {
		t.Fatal(e)
	}
	defer root.Close()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	qctx, qcancel := context.WithCancel(ctx)
	defer qcancel()
	r := &receiver{root: root, dest: base, stateDir: state, stop: ctx, slots: make(chan struct{}, 2)}
	q := &session{id: "session", peer: "127.0.0.1", approved: true, ctx: qctx, cancel: qcancel, total: 4096, expires: time.Now().Add(time.Minute), files: map[string]*item{"file": {meta: fileMeta{Name: "timeout.bin", Size: 4096}, token: "token"}}}
	r.current = q
	srv := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, req *http.Request) { r.handler().ServeHTTP(shortDeadlineWriter{w}, req) }))
	defer srv.Close()
	client := srv.Client()
	client.Timeout = 5 * time.Second
	endpoint := srv.URL + "/api/localsend/v2/upload?sessionId=session&fileId=file&token=token"
	pr, pw := io.Pipe()
	defer pw.Close()
	done := make(chan int, 1)
	go func() {
		resp, err := client.Post(endpoint, "application/octet-stream", pr)
		if err != nil {
			done <- 0
			return
		}
		resp.Body.Close()
		done <- resp.StatusCode
	}()
	if _, e = pw.Write(make([]byte, 1024)); e != nil {
		t.Fatal(e)
	}
	until := time.Now().Add(3 * time.Second)
	for {
		r.mu.Lock()
		failed := q.files["file"].failed
		got := q.received
		r.mu.Unlock()
		if failed {
			if got != 0 {
				t.Fatal("timeout progress not rolled back")
			}
			break
		}
		if time.Now().After(until) {
			t.Fatal("stalled upload did not time out")
		}
		time.Sleep(10 * time.Millisecond)
	}
	pw.Close()
	<-done
	if files, _ := os.ReadDir(base); len(files) != 0 {
		t.Fatalf("timeout left partial: %v", files)
	}
	// Idle failed sessions expire, revoke old tokens and allow fresh approval.
	r.mu.Lock()
	q.expires = time.Now().Add(-time.Second)
	r.mu.Unlock()
	r.expire()
	if r.current != nil || r.last != "failed" {
		t.Fatal("idle failed session not expired")
	}
	resp, e := client.Post(endpoint, "application/octet-stream", bytes.NewReader(make([]byte, 4096)))
	if e != nil {
		t.Fatal(e)
	}
	defer resp.Body.Close()
	if resp.StatusCode != 403 {
		t.Fatalf("expired token accepted: %d", resp.StatusCode)
	}
}
