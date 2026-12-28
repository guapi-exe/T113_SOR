package main

import (
	"bytes"
	"golang.org/x/crypto/ssh"
	"io"
	"net"
	"strings"
	"testing"
	"time"
)

func TestAddressAndProbePolicy(t *testing.T) {
	for _, bad := range []string{"/../../proc", "/media;id", "/mnt/foo'", "/data/../other", "/data`id`", "/data\n", "/volume1/*", "//", "-xyz"} {
		if valid("192.168.1.2:22", "reader", "-", bad) {
			t.Fatal(bad)
		}
	}
	for _, a := range []string{"169.254.169.254:22", "1.2.3.4:22", "localhost:22", "[::1]:22", "192.168.1.1:0"} {
		if valid(a, "reader", "-", "/") {
			t.Fatal(a)
		}
	}
	if !valid("10.1.2.3:2022", "dsc-reader", "-", "/volume1") {
		t.Fatal("valid NAS")
	}
}
func TestPinnedConnection(t *testing.T) {
	folder := t.TempDir()
	key, err := identity(folder)
	if err != nil {
		t.Fatal(err)
	}
	reload, err := identity(folder)
	if err != nil || !bytes.Equal(key.PublicKey().Marshal(), reload.PublicKey().Marshal()) {
		t.Fatal("identity changed")
	}
	host, err := identity(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	pin := ssh.FingerprintSHA256(host.PublicKey())
	for _, tc := range []struct {
		pin     string
		want    int
		payload string
	}{
		{"-", checkHost, ""}, {ssh.FingerprintSHA256(key.PublicKey()), changedHost, ""},
		{pin, 0, "node_memory_MemTotal_bytes 4096\n"}, {pin, tooLarge, strings.Repeat("a", 65537)},
	} {
		ln, err := net.Listen("tcp4", "127.0.0.1:0")
		if err != nil {
			t.Fatal(err)
		}
		cmd := make(chan string, 1)
		auth := make(chan bool, 3)
		go func() {
			defer close(cmd)
			defer close(auth)
			conn, e := ln.Accept()
			if e != nil {
				return
			}
			defer conn.Close()
			conn.SetDeadline(time.Now().Add(5 * time.Second))
			cfg := ssh.ServerConfig{PublicKeyCallback: func(meta ssh.ConnMetadata, pub ssh.PublicKey) (*ssh.Permissions, error) {
				auth <- true
				if meta.User() != "reader" || !bytes.Equal(pub.Marshal(), key.PublicKey().Marshal()) {
					return nil, io.EOF
				}
				return nil, nil
			}}
			cfg.AddHostKey(host)
			c, chs, r, e := ssh.NewServerConn(conn, &cfg)
			if e != nil {
				return
			}
			defer c.Close()
			go ssh.DiscardRequests(r)
			for ch := range chs {
				if ch.ChannelType() != "session" {
					ch.Reject(ssh.Prohibited, "session only")
					continue
				}
				stream, reqs, e := ch.Accept()
				if e != nil {
					return
				}
				for req := range reqs {
					if req.Type != "exec" {
						req.Reply(false, nil)
						continue
					}
					var p struct{ Command string }
					ssh.Unmarshal(req.Payload, &p)
					cmd <- p.Command
					req.Reply(true, nil)
					io.WriteString(stream, tc.payload)
					stream.SendRequest("exit-status", false, []byte{0, 0, 0, 0})
					stream.Close()
					break
				}
			}
		}()
		conn, e := net.Dial("tcp4", ln.Addr().String())
		if e != nil {
			t.Fatal(e)
		}
		var buf bytes.Buffer
		got := sample(conn, "reader", tc.pin, "/volume1", key, &buf)
		ln.Close()
		if got != tc.want || !strings.HasPrefix(buf.String(), "dsc_host "+pin+"\n") {
			t.Fatalf("got %d want %d", got, tc.want)
		}
		x := <-cmd
		if tc.pin != pin {
			if <-auth || x != "" {
				t.Fatal("sent credentials or command to unknown host")
			}
		} else if !strings.HasPrefix(x, "mount='/volume1'\n") || !strings.Contains(x, "/proc/stat") {
			t.Fatal("wrong probe")
		}
		if got == 0 && !strings.HasSuffix(buf.String(), tc.payload) {
			t.Fatal("missing metric")
		}
	}
}
