// A Go program that does what user/linux/wiped.c does, the way Go programs do
// it: a config is decrypted, used for a request over loopback from other
// goroutines, zeroed, and the program deletes itself. tests/qemu/go_gate.py
// traces the zeros back to the plaintext and to the store that made it.
package main

import (
	"bufio"
	"crypto/rc4"
	"fmt"
	"net"
	"os"
	"os/exec"
	"runtime"
	"strings"
	"sync"
	"time"
)

const size = 64

// Config is global, so its address is in the symbol table.
var Config [size]byte

var key = []byte("not-a-secret")

//go:noinline
func decrypt(sealed []byte) {
	c, _ := rc4.NewCipher(key)
	c.XORKeyStream(Config[:], sealed)
}

//go:noinline
func wipe() {
	for i := range Config {
		Config[i] = 0
	}
}

func main() {
	if len(os.Args) > 1 && os.Args[1] == "child" {
		fmt.Println("child of", os.Args[2])
		return
	}
	plain := make([]byte, size)
	copy(plain, "/gate?campaign=go-0001&t=s3cr3t")
	sealed := make([]byte, size)
	c, _ := rc4.NewCipher(key)
	c.XORKeyStream(sealed, plain)
	for i := range plain {
		plain[i] = 0
	}

	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		fmt.Println("go: listen:", err)
		os.Exit(1)
	}
	var wg sync.WaitGroup
	got := make(chan string, 1)
	wg.Add(1)
	go func() {
		defer wg.Done()
		s, err := l.Accept()
		if err != nil {
			got <- err.Error()
			return
		}
		line, _ := bufio.NewReader(s).ReadString('\n')
		fmt.Fprint(s, "ok\n")
		s.Close()
		got <- strings.TrimRight(line, "\x00\n")
	}()

	decrypt(sealed)
	s, err := net.DialTimeout("tcp", l.Addr().String(), 5*time.Second)
	if err != nil {
		fmt.Println("go: dial:", err)
		os.Exit(1)
	}
	fmt.Fprintf(s, "%s\n", Config[:])
	reply, _ := bufio.NewReader(s).ReadString('\n')
	s.Close()
	wg.Wait()
	wipe()

	// Goroutines, garbage, timers.
	sums := make(chan int)
	for g := 0; g < 8; g++ {
		go func(g int) {
			n := 0
			for i := 0; i < 2000; i++ {
				n += len(fmt.Sprint(i * g))
			}
			time.Sleep(time.Millisecond)
			sums <- n
		}(g)
	}
	total := 0
	for g := 0; g < 8; g++ {
		total += <-sums
	}
	runtime.GC()

	exe, err := os.Executable()
	out, xerr := exec.Command(exe, "child", "go").CombinedOutput()
	rerr := os.Remove(exe)
	fmt.Printf("go: reply %q, server saw %d bytes, sum %d, executable %v, child %q %v, removed %v\n", strings.TrimSpace(reply), len(<-got), total, err, strings.TrimSpace(string(out)), xerr, rerr)
}
