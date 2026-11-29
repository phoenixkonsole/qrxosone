// wgpeer: a WireGuard server in user space (wireguard-go with gVisor's netstack, no TUN device) to
// test qrxnetd's WireGuard mode end to end on one machine. Inside the tunnel it is 10.0.0.1 and
// serves HTTP on port 80 and DNS on port 53 (test.qrx and big.qrx are 10.0.0.1).
//
//	wgpeer KEYDIR LISTENPORT        writes KEYDIR/server.pub, KEYDIR/client.key, client.pub
//	GET /       a line with the client's tunnel address
//	GET /big    1 MiB of a known pattern
package main

import (
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"fmt"
	"log"
	"net"
	"net/http"
	"net/netip"
	"os"
	"path/filepath"
	"strings"

	"golang.org/x/crypto/curve25519"
	"golang.zx2c4.com/wireguard/conn"
	"golang.zx2c4.com/wireguard/device"
	"golang.zx2c4.com/wireguard/tun/netstack"
)

func keypair() (priv, pub [32]byte) {
	if _, err := rand.Read(priv[:]); err != nil {
		log.Fatal(err)
	}
	priv[0] &= 248
	priv[31] = (priv[31] & 127) | 64
	p, err := curve25519.X25519(priv[:], curve25519.Basepoint)
	if err != nil {
		log.Fatal(err)
	}
	copy(pub[:], p)
	return
}

// dns answers A queries for *.qrx with 10.0.0.1, everything else with NXDOMAIN
func dns(q []byte) []byte {
	if len(q) < 12 {
		return nil
	}
	i := 12
	var labels []string
	for i < len(q) && q[i] != 0 {
		n := int(q[i])
		if i+1+n > len(q) {
			return nil
		}
		labels = append(labels, string(q[i+1:i+1+n]))
		i += 1 + n
	}
	i++ // the zero
	if i+4 > len(q) {
		return nil
	}
	qtype := int(q[i])<<8 | int(q[i+1])
	question := q[12 : i+4]
	name := strings.ToLower(strings.Join(labels, "."))
	r := append([]byte{}, q[:2]...)
	found := strings.HasSuffix(name, ".qrx") && qtype == 1
	if found {
		r = append(r, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0)
	} else {
		r = append(r, 0x81, 0x83, 0, 1, 0, 0, 0, 0, 0, 0)
	}
	r = append(r, question...)
	if found {
		r = append(r, 0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 10, 0, 0, 1)
	}
	log.Printf("dns %s type %d: found %v", name, qtype, found)
	return r
}

func main() {
	if len(os.Args) != 3 {
		log.Fatal("usage: wgpeer KEYDIR LISTENPORT")
	}
	dir, port := os.Args[1], os.Args[2]
	spriv, spub := keypair()
	cpriv, cpub := keypair()
	b64 := base64.StdEncoding.EncodeToString
	os.WriteFile(filepath.Join(dir, "server.pub"), []byte(b64(spub[:])), 0600)
	os.WriteFile(filepath.Join(dir, "client.key"), []byte(b64(cpriv[:])), 0600)
	os.WriteFile(filepath.Join(dir, "client.pub"), []byte(b64(cpub[:])), 0600)

	tun, tnet, err := netstack.CreateNetTUN([]netip.Addr{netip.MustParseAddr("10.0.0.1")}, nil, 1420)
	if err != nil {
		log.Fatal(err)
	}
	dev := device.NewDevice(tun, conn.NewDefaultBind(), device.NewLogger(device.LogLevelError, "wg: "))
	cfg := fmt.Sprintf("private_key=%s\nlisten_port=%s\npublic_key=%s\nallowed_ip=10.0.0.2/32\n",
		hex.EncodeToString(spriv[:]), port, hex.EncodeToString(cpub[:]))
	if err := dev.IpcSet(cfg); err != nil {
		log.Fatal(err)
	}
	if err := dev.Up(); err != nil {
		log.Fatal(err)
	}

	udp, err := tnet.ListenUDPAddrPort(netip.MustParseAddrPort("10.0.0.1:53"))
	if err != nil {
		log.Fatal(err)
	}
	go func() {
		buf := make([]byte, 1500)
		for {
			n, from, err := udp.ReadFrom(buf)
			if err != nil {
				return
			}
			if r := dns(buf[:n]); r != nil {
				udp.WriteTo(r, from)
			}
		}
	}()

	ln, err := tnet.ListenTCP(&net.TCPAddr{IP: net.IPv4(10, 0, 0, 1), Port: 80})
	if err != nil {
		log.Fatal(err)
	}
	mux := http.NewServeMux()
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		log.Printf("http %s from %s", r.URL.Path, r.RemoteAddr)
		fmt.Fprintf(w, "hello through wireguard, you are %s\n", r.RemoteAddr)
	})
	mux.HandleFunc("/big", func(w http.ResponseWriter, r *http.Request) {
		log.Printf("http /big from %s", r.RemoteAddr)
		b := make([]byte, 1<<20)
		for i := range b {
			b[i] = byte(i * 7 % 251)
		}
		w.Write(b)
	})
	log.Printf("READY: udp 127.0.0.1:%s, tunnel 10.0.0.1 (http 80, dns 53)", port)
	log.Fatal(http.Serve(ln, mux))
}
