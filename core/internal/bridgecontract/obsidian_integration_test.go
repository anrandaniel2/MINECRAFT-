package bridgecontract

import (
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"testing"
	"time"
)

// This fixture uses the generated Go contract and the real native executable; it does not
// replace the core or duplicate networking. It deliberately uses only the standard library.
func TestObsidianBridge(t *testing.T) {
	binaryPath := os.Getenv("OBSIDIAN_TEST_BINARY")
	if binaryPath == "" {
		t.Skip("set OBSIDIAN_TEST_BINARY to exercise the native client")
	}
	if runtime.GOOS == "windows" {
		t.Skip("Unix socket fixture; Windows publication is covered by native unit tests")
	}
	dir := t.TempDir()
	control, err := net.Listen("unix", filepath.Join(dir, ControlUnixEndpointName))
	if err != nil {
		t.Fatal(err)
	}
	defer control.Close()
	session, err := net.Listen("unix", filepath.Join(dir, SessionUnixEndpointName))
	if err != nil {
		t.Fatal(err)
	}
	defer session.Close()
	errors := make(chan error, 2)
	go func() { errors <- obsidianControl(control) }()
	go func() { errors <- obsidianSession(session) }()
	cmd := exec.Command(binaryPath, "--bridge")
	cmd.Env = append(os.Environ(), "OBSIDIAN_TEST_SOCKET="+dir)
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("native bridge: %v\n%s", err, out)
	}
	for i := 0; i < 2; i++ {
		select {
		case err := <-errors:
			if err != nil {
				t.Fatal(err)
			}
		case <-time.After(5 * time.Second):
			t.Fatal("bridge fixture timed out")
		}
	}
}

func obsidianRead(conn net.Conn) ([]byte, error) {
	_ = conn.SetDeadline(time.Now().Add(5 * time.Second))
	var header [4]byte
	if _, err := io.ReadFull(conn, header[:]); err != nil {
		return nil, err
	}
	n := binary.BigEndian.Uint32(header[:])
	if n == 0 || n > MaxFrameLen {
		return nil, fmt.Errorf("invalid frame %d", n)
	}
	body := make([]byte, n)
	_, err := io.ReadFull(conn, body)
	return body, err
}
func obsidianWrite(conn net.Conn, body []byte) error {
	frame := make([]byte, 4+len(body))
	binary.BigEndian.PutUint32(frame, uint32(len(body)))
	copy(frame[4:], body)
	_, err := conn.Write(frame)
	return err
}
func obsidianControl(listener net.Listener) error {
	conn, err := listener.Accept()
	if err != nil {
		return err
	}
	defer conn.Close()
	body, err := obsidianRead(conn)
	if err != nil {
		return err
	}
	var request struct {
		JSONRPC string `json:"jsonrpc"`
		ID      uint64 `json:"id"`
		Method  string `json:"method"`
	}
	if err = json.Unmarshal(body, &request); err != nil {
		return err
	}
	if request.JSONRPC != JSONRPCVersion || request.ID != 1 || request.Method != MethodStatus {
		return fmt.Errorf("bad control request: %+v", request)
	}
	return obsidianWrite(conn, []byte(`{"jsonrpc":"2.0","id":1,"result":{"schema_version":1,"lifecycle":"running","pack_admission":{"attempt_id":0,"offer":"none","pack_count":0,"total_bytes":0,"acquisition":"none","cache_loads":0,"cache_hits":0,"cache_misses":0,"cache_stores":0,"cache_errors":0,"downstream_outcome":"none","application":"unavailable"}}}`))
}
func obsidianSession(listener net.Listener) error {
	conn, err := listener.Accept()
	if err != nil {
		return err
	}
	defer conn.Close()
	body, err := obsidianRead(conn)
	if err != nil {
		return err
	}
	if len(body) < 2 || body[0] != SessionKindConnect {
		return fmt.Errorf("expected connect: %v", body)
	}
	var request struct {
		Protocol    int             `json:"protocol"`
		ClientCache bool            `json:"client_cache"`
		ClientData  json.RawMessage `json:"client_data"`
	}
	if err = json.Unmarshal(body[1:], &request); err != nil {
		return err
	}
	if request.Protocol != int(WireProtocol) || !request.ClientCache || len(request.ClientData) == 0 {
		return fmt.Errorf("bad connect: %+v", request)
	}
	metadata := []byte(`{"identity":{"display_name":"Native","xuid":"42","uuid":"uuid"},"client_cache":true,"packs_required":false,"packs":[]}`)
	handoff := []byte{SessionKindHandoff, 0, 0, 0, 0}
	binary.BigEndian.PutUint32(handoff[1:5], uint32(len(metadata)))
	handoff = append(handoff, metadata...)
	handoff = append(handoff, 1, byte(StartGamePacketID))
	if err = obsidianWrite(conn, handoff); err != nil {
		return err
	}
	pack := []byte{SessionKindPackData, 0, 0, 0, 0, 'a', 'b', 'c'}
	if err = obsidianWrite(conn, pack); err != nil {
		return err
	}
	if err = obsidianWrite(conn, []byte{SessionKindBatch, 1, 12}); err != nil {
		return err
	}
	if err = obsidianWrite(conn, append([]byte{SessionKindTransfer}, []byte(`{"address":"127.0.0.1","port":19132,"reload_world":false}`)...)); err != nil {
		return err
	}
	if err = obsidianWrite(conn, append([]byte{SessionKindDisconnect}, []byte(`{"reason":7,"message":"bye","filtered_message":"bye","hide_screen":false}`)...)); err != nil {
		return err
	}
	return nil
}
