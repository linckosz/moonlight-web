package main

import (
	"fmt"
	"testing"
)

func TestAddSessionCap(t *testing.T) {
	line := &hostLine{id: "h", sessions: map[string]*session{}}
	for i := 0; i < 2; i++ {
		if code := line.addSession(&session{id: fmt.Sprint("s", i)}, 2); code != "" {
			t.Fatalf("session %d refused under the cap: %q", i, code)
		}
	}
	if code := line.addSession(&session{id: "s2"}, 2); code != codeBusy {
		t.Fatalf("third session with max 2: got %q, want %q", code, codeBusy)
	}
}

func TestAddSessionNoCap(t *testing.T) {
	line := &hostLine{id: "h", sessions: map[string]*session{}}
	for i := 0; i < 200; i++ {
		if code := line.addSession(&session{id: fmt.Sprint("s", i)}, 0); code != "" {
			t.Fatalf("session %d refused with max 0: %q", i, code)
		}
	}
	line.mu.Lock()
	line.gone = true
	line.mu.Unlock()
	if code := line.addSession(&session{id: "late"}, 0); code != codeOffline {
		t.Fatalf("gone line with max 0: got %q, want %q", code, codeOffline)
	}
}

func TestMaxSessionsSetting(t *testing.T) {
	t.Setenv("MW_RDV_OWNER_SECRET", "test-secret")
	for _, c := range []struct {
		v    string
		want int
	}{{"", 4}, {"0", 0}, {"100", 100}, {"-1", 4}, {"x", 4}} {
		t.Setenv("MW_RDV_MAX_SESSIONS", c.v)
		if got := loadConfig().maxSessions; got != c.want {
			t.Errorf("MW_RDV_MAX_SESSIONS=%q: got %d, want %d", c.v, got, c.want)
		}
	}
}
