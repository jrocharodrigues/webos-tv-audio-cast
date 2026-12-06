package main

import (
	"bufio"
	"context"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/vishen/go-chromecast/application"
	"github.com/vishen/go-chromecast/dns"
)

const (
	sampleRate = 48000
	chunkSize  = 65536
	keepChunks = 600
	ringFile   = "/tmp/webos-tv-native-ring.bin"
	ringMax    = 40 * 1024 * 1024
	pidFile    = "/tmp/webos-tv-native-cast.pid"
	portFile   = "/tmp/webos-tvcast-daemon.port"
)

type Config struct {
	Device    string `json:"device,omitempty"`
	TvName    string `json:"tv_name,omitempty"`
	HostIP    string `json:"host_ip,omitempty"`
	AutoStart bool   `json:"auto_start,omitempty"`
}

type Target struct {
	Name string `json:"name"`
	Host string `json:"host,omitempty"`
	Port string `json:"port,omitempty"`
	Type string `json:"type,omitempty"`
}

type ringChunk struct {
	seq  uint64
	data []byte
}

var (
	exeDir     string
	cfgPath    string
	audioDev   = "hw:0,10"
	listenPort int

	ringMu sync.Mutex
	chunks []ringChunk
	seqNum uint64

	arecordMu   sync.Mutex
	arecordCmd  *exec.Cmd
	captureUp   bool

	stateMu       sync.Mutex
	menuClients   = 0
	menuOpen      = true
	casting       = false
	castStartedAt time.Time
	liveClients   = 0
	shuttingDown  = false

	eventSubsMu sync.Mutex
	eventSubs   = map[chan statusResp]struct{}{}
	notifyCh    = make(chan struct{}, 1)

	sourceMu sync.Mutex
	source   = "TV Audio"

	targetsMu    sync.Mutex
	targetsCache *targetsResp
	targetsAt    time.Time

	tvNameMu    sync.Mutex
	tvNameCache string
	tvNameAt    time.Time

	gcMu sync.Mutex
)

type targetsResp struct {
	Targets []Target `json:"targets"`
	Current string   `json:"current,omitempty"`
}

func loadCfg() Config {
	var c Config
	b, err := os.ReadFile(cfgPath)
	if err != nil {
		return c
	}
	_ = json.Unmarshal(b, &c)
	return c
}

func saveCfg(c Config) error {
	b, err := json.MarshalIndent(c, "", "  ")
	if err != nil {
		return err
	}
	tmp := cfgPath + ".tmp"
	if err := os.WriteFile(tmp, b, 0644); err != nil {
		return err
	}
	return os.Rename(tmp, cfgPath)
}

func getTVName() string {
	if n := loadCfg().TvName; n != "" {
		return n
	}
	tvNameMu.Lock()
	defer tvNameMu.Unlock()
	if tvNameCache != "" && time.Since(tvNameAt) < time.Hour {
		return tvNameCache
	}
	ctx, cancel := context.WithTimeout(context.Background(), 8*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, "luna-send", "-n", "1", "-f",
		"luna://com.webos.service.tv.systemproperty/getSystemInfo",
		`{"keys":["modelName"]}`).Output()
	if err == nil {
		re := regexp.MustCompile(`"modelName"\s*:\s*"([^"]+)"`)
		if m := re.FindSubmatch(out); len(m) == 2 {
			tvNameCache = string(m[1])
			tvNameAt = time.Now()
			return tvNameCache
		}
	}
	return "LG TV"
}

func getHostIP() string {
	if ip := loadCfg().HostIP; ip != "" {
		return ip
	}
	ifaces, err := net.Interfaces()
	if err == nil {
		for _, iface := range ifaces {
			if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagLoopback != 0 {
				continue
			}
			addrs, _ := iface.Addrs()
			for _, a := range addrs {
				if ipnet, ok := a.(*net.IPNet); ok {
					if v4 := ipnet.IP.To4(); v4 != nil && !v4.IsLoopback() {
						return v4.String()
					}
				}
			}
		}
	}
	return "127.0.0.1"
}

func shutdownServer(reason string) {
	stateMu.Lock()
	if shuttingDown {
		stateMu.Unlock()
		return
	}
	shuttingDown = true
	stateMu.Unlock()

	fmt.Printf("webos-tvcast-daemon: shutting down (%s)\n", reason)

	arecordMu.Lock()
	cmd := arecordCmd
	arecordMu.Unlock()
	if cmd != nil && cmd.Process != nil {
		_ = cmd.Process.Signal(syscall.SIGTERM)
		time.Sleep(300 * time.Millisecond)
		_ = cmd.Process.Kill()
	}
	_ = os.Remove(pidFile)
	_ = os.Remove(portFile)
	os.Exit(0)
}

func deferredShutdown(reason string) {
	go func() {
		time.Sleep(150 * time.Millisecond)
		shutdownServer(reason)
	}()
}

// --- Capture & ring buffer ---------------------------------------------------

func ringFileAppend(data []byte) {
	if st, err := os.Stat(ringFile); err == nil && st.Size() >= ringMax {
		_ = os.WriteFile(ringFile, nil, 0644)
	}
	f, err := os.OpenFile(ringFile, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0644)
	if err != nil {
		return
	}
	_, _ = f.Write(data)
	_ = f.Close()
}

func ringFilePreload() {
	b, err := os.ReadFile(ringFile)
	if err != nil {
		return
	}
	ringMu.Lock()
	defer ringMu.Unlock()
	for i := 0; i+chunkSize <= len(b); i += chunkSize {
		seqNum++
		c := make([]byte, chunkSize)
		copy(c, b[i:i+chunkSize])
		chunks = append(chunks, ringChunk{seq: seqNum, data: c})
	}
	if len(chunks) > keepChunks {
		chunks = chunks[len(chunks)-keepChunks:]
	}
}

func captureLoop() {
	for {
		stateMu.Lock()
		sd := shuttingDown
		stateMu.Unlock()
		if sd {
			return
		}

		cmd := exec.Command("arecord", "-D", audioDev, "-f", "S16_LE", "-c", "2",
			"-r", strconv.Itoa(sampleRate), "-t", "raw", "-")
		stdout, err := cmd.StdoutPipe()
		if err != nil {
			time.Sleep(3 * time.Second)
			continue
		}
		if err := cmd.Start(); err != nil {
			fmt.Println("arecord failed:", err)
			time.Sleep(3 * time.Second)
			continue
		}

		arecordMu.Lock()
		arecordCmd = cmd
		captureUp = true
		arecordMu.Unlock()

		buf := make([]byte, chunkSize)
		for {
			_, err := io.ReadFull(stdout, buf)
			if err != nil {
				break
			}
			cp := make([]byte, chunkSize)
			copy(cp, buf)
			ringMu.Lock()
			seqNum++
			chunks = append(chunks, ringChunk{seq: seqNum, data: cp})
			if len(chunks) > keepChunks {
				chunks = chunks[len(chunks)-keepChunks:]
			}
			ringMu.Unlock()
			ringFileAppend(cp)
		}

		arecordMu.Lock()
		captureUp = false
		arecordCmd = nil
		arecordMu.Unlock()
		_ = cmd.Process.Kill()
		_ = cmd.Wait()
		time.Sleep(2 * time.Second)
	}
}

func wavHeader(zero bool) []byte {
	h := make([]byte, 44)
	copy(h[0:4], "RIFF")
	sz := uint32(0xFFFFFFFF)
	if zero {
		sz = 0
	}
	binary.LittleEndian.PutUint32(h[4:8], sz)
	copy(h[8:12], "WAVE")
	copy(h[12:16], "fmt ")
	binary.LittleEndian.PutUint32(h[16:20], 16)
	binary.LittleEndian.PutUint16(h[20:22], 1)
	binary.LittleEndian.PutUint16(h[22:24], 2)
	binary.LittleEndian.PutUint32(h[24:28], sampleRate)
	binary.LittleEndian.PutUint32(h[28:32], sampleRate*4)
	binary.LittleEndian.PutUint16(h[32:34], 4)
	binary.LittleEndian.PutUint16(h[34:36], 16)
	copy(h[36:40], "data")
	binary.LittleEndian.PutUint32(h[40:44], sz)
	return h
}

// --- Chromecast discovery & control ------------------------------------------

func discoverTargets(force bool) targetsResp {
	targetsMu.Lock()
	if !force && targetsCache != nil && time.Since(targetsAt) < 60*time.Second {
		res := *targetsCache
		targetsMu.Unlock()
		res.Current = loadCfg().Device
		return res
	}
	targetsMu.Unlock()

	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	ch, err := dns.DiscoverCastDNSEntries(ctx, nil)
	var list []Target
	seen := map[string]bool{}
	if err == nil {
		for e := range ch {
			name := e.GetName()
			if name == "" || seen[name] {
				continue
			}
			seen[name] = true
			typ := "tv"
			if strings.Contains(e.Device, "Group") {
				typ = "group"
			} else if strings.Contains(e.Device, "Audio") || strings.Contains(e.Device, "Mini") || strings.Contains(e.Device, "Home") {
				typ = "audio"
			}
			list = append(list, Target{
				Name: name,
				Host: e.GetAddr(),
				Port: strconv.Itoa(e.GetPort()),
				Type: typ,
			})
		}
	}

	cur := loadCfg().Device
	if cur != "" && !seen[cur] {
		list = append(list, Target{Name: cur, Type: "tv"})
	}

	res := targetsResp{Targets: list, Current: cur}
	targetsMu.Lock()
	targetsCache = &res
	targetsAt = time.Now()
	targetsMu.Unlock()
	return res
}

func resolveEndpoint(name string) (string, int, error) {
	if name == "" {
		return "", 0, fmt.Errorf("no device configured")
	}
	targetsMu.Lock()
	c := targetsCache
	targetsMu.Unlock()
	if c != nil {
		for _, t := range c.Targets {
			if t.Name == name && t.Host != "" {
				p, err := strconv.Atoi(t.Port)
				if err != nil || p == 0 {
					p = 8009
				}
				return t.Host, p, nil
			}
		}
	}
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	entry, err := dns.DiscoverCastDNSEntryByName(ctx, nil, name)
	if err != nil {
		return "", 0, err
	}
	return entry.GetAddr(), entry.GetPort(), nil
}

func connectApp(name string) (*application.Application, error) {
	host, p, err := resolveEndpoint(name)
	if err != nil {
		return nil, err
	}
	app := application.NewApplication(application.WithConnectionRetries(2))
	if err := app.Start(host, p); err != nil {
		return nil, err
	}
	return app, nil
}

type statusResp struct {
	State   string   `json:"state"`
	Title   *string  `json:"title"`
	Volume  *float32 `json:"volume"`
	Muted   *bool    `json:"muted"`
	Capture bool     `json:"capture"`
	Source  string   `json:"source"`
	URL     string   `json:"url"`
}

func gcStatus() statusResp {
	arecordMu.Lock()
	capUp := captureUp
	arecordMu.Unlock()
	sourceMu.Lock()
	src := source
	sourceMu.Unlock()

	res := statusResp{
		State:   "idle",
		Capture: capUp,
		Source:  src,
		URL:     fmt.Sprintf("http://%s:%d/live.wav", getHostIP(), listenPort),
	}

	dev := loadCfg().Device
	if dev == "" {
		return res
	}

	gcMu.Lock()
	defer gcMu.Unlock()

	app, err := connectApp(dev)
	if err != nil {
		res.State = "unknown"
		return res
	}
	defer func() { _ = app.Close(false) }()

	_, media, vol := app.Status()
	if vol != nil {
		lvl := vol.Level
		mut := vol.Muted
		res.Volume = &lvl
		res.Muted = &mut
	}
	if media != nil && media.PlayerState != "" {
		res.State = media.PlayerState
		if media.PlayerState == "PLAYING" {
			t := getTVName()
			res.Title = &t
		}
	}
	return res
}

// --- webOS Luna watchers -----------------------------------------------------

var appNames = map[string]string{
	"com.webos.app.livetv":        "Live TV",
	"com.webos.app.hdmi1":         "HDMI 1",
	"com.webos.app.hdmi2":         "HDMI 2",
	"com.webos.app.hdmi3":         "HDMI 3",
	"com.webos.app.hdmi4":         "HDMI 4",
	"youtube.leanback.v4":         "YouTube",
	"com.spotify.tv.app":          "Spotify",
	"com.webos.app.netflix":       "Netflix",
	"com.webos.app.amazon":        "Prime Video",
	"com.webos.app.apple":         "Apple TV",
	"com.webos.app.discoveryplus": "Discovery+",
}

func friendlyApp(id string) string {
	if id == "" {
		return "TV Audio"
	}
	if n, ok := appNames[id]; ok {
		return n
	}
	parts := strings.Split(id, ".")
	return parts[len(parts)-1]
}

func sourceWatch() {
	re := regexp.MustCompile(`"appId"\s*:\s*"([^"]+)"`)
	for {
		cmd := exec.Command("luna-send", "-i",
			"luna://com.webos.service.applicationManager/getForegroundAppInfo",
			`{"subscribe":true}`)
		stdout, err := cmd.StdoutPipe()
		if err == nil && cmd.Start() == nil {
			sc := bufio.NewScanner(stdout)
			for sc.Scan() {
				if m := re.FindStringSubmatch(sc.Text()); len(m) == 2 {
					id := m[1]
					if id == "com.impecabel.webostvcast" || id == "com.github.jrocharodrigues.webostvcast" {
						continue
					}
					sourceMu.Lock()
					source = friendlyApp(id)
					sourceMu.Unlock()
					triggerEventBroadcast()
				}
			}
			_ = cmd.Wait()
		}
		time.Sleep(5 * time.Second)
	}
}

func powerWatch() {
	wasActive := true
	reState := regexp.MustCompile(`"state"\s*:\s*"([^"]+)"`)
	reOnOff := regexp.MustCompile(`"onOff"\s*:\s*"([^"]+)"`)
	for {
		cmd := exec.Command("luna-send", "-i",
			"luna://com.webos.service.tvpower/power/getPowerState",
			`{"subscribe":true}`)
		stdout, err := cmd.StdoutPipe()
		if err == nil && cmd.Start() == nil {
			sc := bufio.NewScanner(stdout)
			for sc.Scan() {
				line := sc.Text()
				var state, onoff string
				if m := reState.FindStringSubmatch(line); len(m) == 2 {
					state = m[1]
				}
				if m := reOnOff.FindStringSubmatch(line); len(m) == 2 {
					onoff = m[1]
				}
				off := (state != "" && state != "Active") || onoff == "off"
				if off && wasActive {
					fmt.Println("power: TV leaving Active — stopping cast")
					if dev := loadCfg().Device; dev != "" {
						gcMu.Lock()
						if app, err := connectApp(dev); err == nil {
							_ = app.StopMedia()
							_ = app.Close(false)
						}
						gcMu.Unlock()
					}
					stateMu.Lock()
					casting = false
					mOpen := menuOpen
					stateMu.Unlock()
					wasActive = false
					triggerEventBroadcast()
					if !mOpen {
						shutdownServer("TV standby")
						return
					}
				} else if !off && !wasActive && state == "Active" {
					wasActive = true
				}
			}
			_ = cmd.Wait()
		}
		time.Sleep(5 * time.Second)
	}
}

func triggerEventBroadcast() {
	select {
	case notifyCh <- struct{}{}:
	default:
	}
}

func eventBroadcaster() {
	for range notifyCh {
		st := gcStatus()
		eventSubsMu.Lock()
		for ch := range eventSubs {
			select {
			case ch <- st:
			default:
			}
		}
		eventSubsMu.Unlock()
	}
}

func lifecycleWatch() {
	idleStrikes := 0
	for {
		time.Sleep(5 * time.Second)
		stateMu.Lock()
		mOpen := menuOpen
		isCasting := casting
		startedAt := castStartedAt
		liveN := liveClients
		stateMu.Unlock()

		if !mOpen {
			if !isCasting {
				shutdownServer("idle with menu closed")
				return
			}
			if time.Since(startedAt) > 20*time.Second {
				st := gcStatus().State
				if (st == "idle" || st == "unknown") && liveN == 0 {
					idleStrikes++
				} else if st == "idle" {
					idleStrikes++
				} else {
					idleStrikes = 0
				}
				if idleStrikes >= 2 {
					stateMu.Lock()
					casting = false
					stateMu.Unlock()
					shutdownServer("cast stopped externally")
					return
				}
			}
		}
	}
}

// --- HTTP handlers -----------------------------------------------------------

func writeJSON(w http.ResponseWriter, code int, v interface{}) {
	b, _ := json.Marshal(v)
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Access-Control-Allow-Origin", "*")
	w.Header().Set("Content-Length", strconv.Itoa(len(b)))
	w.WriteHeader(code)
	_, _ = w.Write(b)
}

func handleLive(w http.ResponseWriter, r *http.Request) {
	stateMu.Lock()
	liveClients++
	stateMu.Unlock()
	defer func() {
		stateMu.Lock()
		if liveClients > 0 {
			liveClients--
		}
		stateMu.Unlock()
	}()

	zero := strings.HasPrefix(r.URL.Path, "/live0.wav")
	w.Header().Set("Content-Type", "audio/wav")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Connection", "close")
	w.WriteHeader(http.StatusOK)

	if _, err := w.Write(wavHeader(zero)); err != nil {
		return
	}
	if f, ok := w.(http.Flusher); ok {
		f.Flush()
	}

	ringMu.Lock()
	backlog := make([][]byte, len(chunks))
	for i, c := range chunks {
		backlog[i] = c.data
	}
	lastSeq := seqNum
	ringMu.Unlock()

	for _, b := range backlog {
		if _, err := w.Write(b); err != nil {
			return
		}
	}
	if f, ok := w.(http.Flusher); ok {
		f.Flush()
	}

	start := time.Now()
	var sentBytes int64
	const byteRate = float64(sampleRate * 4)

	for {
		select {
		case <-r.Context().Done():
			return
		default:
		}

		var pending [][]byte
		ringMu.Lock()
		if seqNum > lastSeq {
			for _, c := range chunks {
				if c.seq > lastSeq {
					pending = append(pending, c.data)
					lastSeq = c.seq
				}
			}
		}
		ringMu.Unlock()

		for _, b := range pending {
			if _, err := w.Write(b); err != nil {
				return
			}
			sentBytes += int64(len(b))
			target := start.Add(time.Duration(float64(sentBytes) / byteRate * float64(time.Second)))
			if wait := time.Until(target); wait > 0 {
				time.Sleep(wait)
			}
		}
		if len(pending) > 0 {
			if f, ok := w.(http.Flusher); ok {
				f.Flush()
			}
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func handleEvents(w http.ResponseWriter, r *http.Request) {
	flusher, ok := w.(http.Flusher)
	if !ok {
		http.Error(w, "streaming unsupported", http.StatusInternalServerError)
		return
	}

	ch := make(chan statusResp, 8)
	eventSubsMu.Lock()
	eventSubs[ch] = struct{}{}
	eventSubsMu.Unlock()

	stateMu.Lock()
	menuClients++
	menuOpen = true
	stateMu.Unlock()

	defer func() {
		eventSubsMu.Lock()
		delete(eventSubs, ch)
		eventSubsMu.Unlock()

		stateMu.Lock()
		if menuClients > 0 {
			menuClients--
		}
		if menuClients == 0 {
			menuOpen = false
		}
		shouldStop := !menuOpen && !casting
		stateMu.Unlock()

		if shouldStop {
			deferredShutdown("menu closed while idle")
		}
	}()

	w.Header().Set("Content-Type", "application/x-ndjson")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Connection", "close")
	w.WriteHeader(http.StatusOK)

	writeLine := func(st statusResp) bool {
		b, err := json.Marshal(st)
		if err != nil {
			return true
		}
		if _, err := w.Write(append(b, '\n')); err != nil {
			return false
		}
		flusher.Flush()
		return true
	}

	if !writeLine(gcStatus()) {
		return
	}

	for {
		select {
		case <-r.Context().Done():
			return
		case st := <-ch:
			if !writeLine(st) {
				return
			}
		}
	}
}

func handleAPI(w http.ResponseWriter, r *http.Request) {
	name := strings.TrimPrefix(r.URL.Path, "/api/")
	q := r.URL.Query()

	switch name {
	case "events":
		handleEvents(w, r)

	case "menu":
		isOpen := q.Get("open") != "0"
		stateMu.Lock()
		menuOpen = isOpen
		shouldStop := !menuOpen && !casting
		stateMu.Unlock()
		if shouldStop {
			deferredShutdown("menu closed while idle")
		}
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true, "menu": isOpen, "stopping": shouldStop})

	case "status":
		writeJSON(w, http.StatusOK, gcStatus())

	case "targets":
		force := q.Get("refresh") == "1"
		writeJSON(w, http.StatusOK, discoverTargets(force))

	case "select":
		target := q.Get("target")
		if target == "" {
			writeJSON(w, http.StatusBadRequest, map[string]interface{}{"ok": false, "error": "target required"})
			return
		}
		cfg := loadCfg()
		cfg.Device = target
		if err := saveCfg(cfg); err != nil {
			writeJSON(w, http.StatusInternalServerError, map[string]interface{}{"ok": false, "error": err.Error()})
			return
		}
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true, "action": "select", "target": target})

	case "start":
		cfg := loadCfg()
		if cfg.Device == "" {
			writeJSON(w, http.StatusBadRequest, map[string]interface{}{"ok": false, "action": "start", "error": "select a cast target first"})
			return
		}
		url := fmt.Sprintf("http://%s:%d/live.wav", getHostIP(), listenPort)
		gcMu.Lock()
		app, err := connectApp(cfg.Device)
		if err == nil {
			err = app.Load(url, 0, "audio/wav", false, true, false)
			_ = app.Close(false)
		}
		gcMu.Unlock()

		if err != nil {
			writeJSON(w, http.StatusOK, map[string]interface{}{"ok": false, "action": "start", "error": err.Error()})
			return
		}
		stateMu.Lock()
		casting = true
		castStartedAt = time.Now()
		stateMu.Unlock()
		triggerEventBroadcast()
		sourceMu.Lock()
		src := source
		sourceMu.Unlock()
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true, "action": "start", "title": getTVName(), "source": src, "url": url})

	case "stop":
		if dev := loadCfg().Device; dev != "" {
			gcMu.Lock()
			if app, err := connectApp(dev); err == nil {
				_ = app.StopMedia()
				_ = app.Close(false)
			}
			gcMu.Unlock()
		}
		stateMu.Lock()
		casting = false
		shouldStop := !menuOpen
		stateMu.Unlock()
		triggerEventBroadcast()
		if shouldStop {
			deferredShutdown("cast stopped while menu closed")
		}
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true})

	case "volume":
		v, err := strconv.ParseFloat(q.Get("value"), 32)
		if err != nil {
			v = 0.4
		}
		if v < 0 {
			v = 0
		} else if v > 1 {
			v = 1
		}
		dev := loadCfg().Device
		if dev == "" {
			writeJSON(w, http.StatusBadRequest, map[string]interface{}{"ok": false, "error": "no device"})
			return
		}
		gcMu.Lock()
		app, err := connectApp(dev)
		if err == nil {
			err = app.SetVolume(float32(v))
			_ = app.Close(false)
		}
		gcMu.Unlock()
		if err != nil {
			writeJSON(w, http.StatusOK, map[string]interface{}{"ok": false, "error": err.Error()})
			return
		}
		triggerEventBroadcast()
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true})

	case "mute":
		st := q.Get("state")
		if st == "" {
			st = "toggle"
		}
		if st == "toggle" {
			cur := gcStatus().Muted
			if cur != nil && *cur {
				st = "off"
			} else {
				st = "on"
			}
		}
		if st != "on" && st != "off" {
			writeJSON(w, http.StatusBadRequest, map[string]interface{}{"ok": false, "error": "state must be on|off"})
			return
		}
		dev := loadCfg().Device
		if dev != "" {
			gcMu.Lock()
			if app, err := connectApp(dev); err == nil {
				_ = app.SetMuted(st == "on")
				_ = app.Close(false)
			}
			gcMu.Unlock()
		}
		triggerEventBroadcast()
		writeJSON(w, http.StatusOK, map[string]interface{}{"ok": true, "muted": st == "on"})

	case "luna":
		svc, mth, pay := q.Get("service"), q.Get("method"), q.Get("payload")
		if pay == "" {
			pay = "{}"
		}
		if svc == "" || mth == "" {
			writeJSON(w, http.StatusBadRequest, map[string]interface{}{"returnValue": false, "errorText": "service and method required"})
			return
		}
		ctx, cancel := context.WithTimeout(context.Background(), 35*time.Second)
		out, err := exec.CommandContext(ctx, "luna-send", "-w", "30", "-n", "1", "-f",
			fmt.Sprintf("luna://%s/%s", svc, mth), pay).Output()
		cancel()
		if err != nil {
			writeJSON(w, http.StatusOK, map[string]interface{}{"returnValue": false, "errorText": err.Error()})
			return
		}
		writeJSON(w, http.StatusOK, map[string]interface{}{"returnValue": true, "out": string(out)})

	default:
		writeJSON(w, http.StatusNotFound, map[string]interface{}{"error": "unknown endpoint"})
	}
}

func main() {
	exe, _ := os.Executable()
	exeDir = filepath.Dir(exe)
	/* If running from runtime/bin/webos-tvcast-daemon, config lives in runtime/ */
	if filepath.Base(exeDir) == "bin" {
		cfgPath = filepath.Join(filepath.Dir(exeDir), "webos-tv-cast-send.json")
	} else {
		cfgPath = filepath.Join(exeDir, "webos-tv-cast-send.json")
	}
	if d := os.Getenv("TV_DEV"); d != "" {
		audioDev = d
	}

	ringFilePreload()
	go eventBroadcaster()
	go captureLoop()
	go powerWatch()
	go sourceWatch()
	go lifecycleWatch()

	sigCh := make(chan os.Signal, 2)
	signal.Notify(sigCh, syscall.SIGINT, syscall.SIGTERM)
	go func() {
		sig := <-sigCh
		shutdownServer(sig.String())
	}()

	mux := http.NewServeMux()
	mux.HandleFunc("/live.wav", handleLive)
	mux.HandleFunc("/live0.wav", handleLive)
	mux.HandleFunc("/api/", handleAPI)

	ln, err := net.Listen("tcp", "0.0.0.0:0")
	if err != nil {
		fmt.Println("listen error:", err)
		shutdownServer("listen error")
	}
	listenPort = ln.Addr().(*net.TCPAddr).Port
	tmpPort := portFile + ".tmp"
	if err := os.WriteFile(tmpPort, []byte(strconv.Itoa(listenPort)+"\n"), 0644); err == nil {
		_ = os.Rename(tmpPort, portFile)
	}

	fmt.Printf("webos-tvcast-daemon: arecord %s -> :%d/live.wav (cfg %s)\n", audioDev, listenPort, cfgPath)
	if err := http.Serve(ln, mux); err != nil {
		fmt.Println("http server error:", err)
		shutdownServer("http error")
	}
}
