// dsc-ssh runs exactly one read-only probe. It never consults the user's ssh
// config, agent, password or shell. The GUI receives only public material.
package main

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	_ "embed"
	"errors"
	"fmt"
	"golang.org/x/crypto/ssh"
	"io"
	"net"
	"net/netip"
	"os"
	"path"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

//go:embed probe.sh
var probe string

const (
	badArgs     = 2
	keyFailed   = 3
	unreachable = 4
	checkHost   = 5
	changedHost = 6
	denied      = 7
	probeFailed = 8
	tooLarge    = 9
)

func identity(dir string) (ssh.Signer, error) {
	file := filepath.Join(dir, "monitor-ed25519.seed")
	if _, err := os.Lstat(file); os.IsNotExist(err) {
		// Only one helper per screen can be admitted by the scheduler. Create
		// exclusively and never rotate a broken key behind the owner's back.
		seed := make([]byte, ed25519.SeedSize)
		if _, err = rand.Read(seed); err != nil {
			return nil, err
		}
		f, err := os.OpenFile(file, os.O_CREATE|os.O_WRONLY|os.O_EXCL, 0600)
		if err == nil {
			_, err = f.Write(seed)
			if err == nil {
				err = f.Sync()
			}
			e := f.Close()
			if err != nil {
				return nil, err
			}
			if e != nil {
				return nil, e
			}
		} else if !os.IsExist(err) {
			return nil, err
		}
	}
	info, err := os.Lstat(file)
	if err != nil || !info.Mode().IsRegular() || info.Size() != ed25519.SeedSize || runtime.GOOS != "windows" && info.Mode().Perm()&0077 != 0 {
		return nil, errors.New("invalid screen identity")
	}
	seed, err := os.ReadFile(file)
	if err != nil || len(seed) != ed25519.SeedSize {
		return nil, errors.New("identity read failed")
	}
	return ssh.NewSignerFromKey(ed25519.NewKeyFromSeed(seed))
}

func allowed(s, extra string, limit int) bool {
	if len(s) == 0 || len(s) > limit {
		return false
	}
	for _, c := range s {
		if !(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || strings.ContainsRune(extra, c)) {
			return false
		}
	}
	return true
}
func valid(endpoint, user, pin, mount string) bool {
	a, err := netip.ParseAddrPort(endpoint)
	return err == nil && a.String() == endpoint && a.Addr().Is4() && a.Addr().IsPrivate() && a.Port() > 0 &&
		allowed(user, "_-.", 32) && user[0] != '-' && user[0] != '.' &&
		(pin == "-" || len(pin) == 50 && strings.HasPrefix(pin, "SHA256:") && allowed(pin[7:], "+/", 43)) &&
		allowed(mount, "_./-", 90) && strings.HasPrefix(mount, "/") && path.Clean(mount) == mount
}

type capped struct {
	data     bytes.Buffer
	exceeded bool
}

func (w *capped) Write(p []byte) (int, error) {
	if len(p) > 65536-w.data.Len() {
		w.exceeded = true
		return len(p), nil
	}
	return w.data.Write(p)
}
func sample(conn net.Conn, user, pin, mount string, signer ssh.Signer, out io.Writer) int {
	defer conn.Close()
	if conn.SetDeadline(time.Now().Add(5*time.Second)) != nil {
		return unreachable
	}
	code := unreachable
	cfg := &ssh.ClientConfig{User: user, Auth: []ssh.AuthMethod{ssh.PublicKeys(signer)},
		HostKeyAlgorithms: []string{ssh.KeyAlgoED25519, ssh.KeyAlgoECDSA256, ssh.KeyAlgoECDSA384, ssh.KeyAlgoECDSA521, ssh.KeyAlgoRSASHA512, ssh.KeyAlgoRSASHA256},
		HostKeyCallback: func(_ string, _ net.Addr, key ssh.PublicKey) error {
			observed := ssh.FingerprintSHA256(key)
			fmt.Fprintln(out, "dsc_host", observed)
			if pin != observed {
				code = changedHost
				if pin == "-" {
					code = checkHost
				}
				return errors.New("host not pinned")
			}
			code = denied
			return nil
		},
	}
	c, chans, reqs, err := ssh.NewClientConn(conn, conn.RemoteAddr().String(), cfg)
	if err != nil {
		return code
	}
	client := ssh.NewClient(c, chans, reqs)
	defer client.Close()
	s, err := client.NewSession()
	if err != nil {
		return probeFailed
	}
	defer s.Close()
	var b capped
	s.Stdout = &b
	s.Stderr = io.Discard
	if err := s.Run("mount='" + mount + "'\n" + strings.ReplaceAll(probe, "\r\n", "\n")); err != nil {
		return probeFailed
	}
	if b.exceeded {
		return tooLarge
	}
	if b.data.Len() == 0 || bytes.IndexByte(b.data.Bytes(), 0) >= 0 {
		return probeFailed
	}
	fmt.Fprintln(out, "dsc_metrics")
	_, _ = out.Write(b.data.Bytes())
	return 0
}
func run(args []string, out io.Writer) int {
	if len(args) != 5 || !valid(args[1], args[2], args[3], args[4]) {
		return badArgs
	}
	signer, err := identity(args[0])
	if err != nil {
		return keyFailed
	}
	fmt.Fprintf(out, "dsc_key %s", ssh.MarshalAuthorizedKey(signer.PublicKey()))
	conn, err := net.DialTimeout("tcp4", args[1], 2500*time.Millisecond)
	if err != nil {
		return unreachable
	}
	return sample(conn, args[2], args[3], args[4], signer, out)
}
func main() { os.Exit(run(os.Args[1:], os.Stdout)) }
