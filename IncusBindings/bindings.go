package main

/*
#include <stdlib.h>
*/
import "C"

import (
	"io"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"sync"
	"unsafe"

	incus "github.com/lxc/incus/client"
	"github.com/lxc/incus/shared/api"
)

type internalPulseSocketAppendType uint

const (
	InternalPulseSocketAppendTypeNone        internalPulseSocketAppendType = 1 << 0
	InternalPulseSocketAppendTypeHome        internalPulseSocketAppendType = 1 << 1
	InternalPulseSocketAppendTypeHomeAndNone                               = InternalPulseSocketAppendTypeNone | InternalPulseSocketAppendTypeHome
)

const errNotConnected = "Not connected to Incus. The connection to the Incus daemon either failed at startup or was closed."

// The uid/gid of the "ubuntu" user that ugm-cli-install.sh creates inside the container. It is the first
// account on a fresh Arch image, so useradd always gives it 1000 - this is a property of the container, not of
// whoever is running the host.
const containerUserID = "1000"

// Where the host's XDG_RUNTIME_DIR is mounted inside the container. Kept in step with the
// environment.XDG_RUNTIME_DIR set on the instance.
const containerRuntimeDir = "/home/ubuntu/1000"

// The state codes IncusGetState reports. Negative values mean the state couldn't be determined rather than that
// the container is stopped, so that the caller can tell "off" apart from "gone" and "couldn't ask".
const (
	containerStateMissing C.char = -2
	containerStateUnknown C.char = -1
	containerStateStopped C.char = 0
	containerStateRunning C.char = 1
)

var (
	c                     incus.InstanceServer
	bConnected            bool
	errorG                string
	errorC                *C.char
	errorMutex            sync.Mutex
	hardcodedPulseSockets = map[string]internalPulseSocketAppendType{
		"/run/user/" + strconv.Itoa(os.Getuid()) + "/pulse/native":     InternalPulseSocketAppendTypeNone,
		"/var/run/user/" + strconv.Itoa(os.Getuid()) + "/pulse/native": InternalPulseSocketAppendTypeNone,
		"/pulse-native":         InternalPulseSocketAppendTypeHomeAndNone,
		"/.config/pulse/native": InternalPulseSocketAppendTypeHome,
		"/.pulse/native":        InternalPulseSocketAppendTypeHome,
		"/run/pulse/native":     InternalPulseSocketAppendTypeNone,
	}
	ranXHost bool = false
)

// setError stores msg for IncusGetError and returns the failure code every exported function reports. Every
// path that fails must go through it: a path that returns non-zero without storing a message makes the caller
// display whatever an older, unrelated call left behind.
func setError(msg string) C.char {
	errorMutex.Lock()
	errorG = msg
	errorMutex.Unlock()
	return -1
}

// requireConnection guards every function that talks to the daemon. IncusCreateConnection leaves the client
// unusable when it fails, and calling into it then panics, which kills the process before the C++ side gets a
// chance to show the connection error.
func requireConnection() bool {
	return bConnected
}

func handleWait(operation incus.Operation) C.char {
	if e := operation.Wait(); e != nil {
		return setError(e.Error())
	}
	return 0
}

func handleWaitRemote(operation incus.RemoteOperation) C.char {
	if e := operation.Wait(); e != nil {
		return setError(e.Error())
	}
	return 0
}

func getContainerHandle(name *C.char) (api.Instance, int) {
	containers, e := IncusGetContainers()
	if e != nil {
		setError(e.Error())
		// -1 Couldn't fetch containers
		return api.Instance{}, -1
	}

	str := C.GoString(name)

	for _, container := range containers {
		if container.Name == str {
			return container, 0
		}
	}

	// -2 Couldn't find container
	return api.Instance{}, -2
}

func updateContainerState(name *C.char, action string, force bool, runOnActive bool) C.char {
	if !requireConnection() {
		return setError(errNotConnected)
	}

	str := C.GoString(name)
	container, e := getContainerHandle(name)
	if e < 0 {
		return setError("Error getting container with the following name: " + str + "; Error code: " + strconv.Itoa(e))
	}

	// The container is already in the requested state, so there is nothing to do. This has to be reported as
	// success: the caller treats every non-zero result as a failure and would raise an error popup for what is
	// simply a no-op, e.g. powering off an already stopped container.
	if runOnActive != container.IsActive() {
		return 0
	}

	op, e2 := c.UpdateInstanceState(
		str, api.InstanceStatePut{Action: action, Timeout: -1, Force: force}, "")
	if e2 != nil {
		return setError(e2.Error())
	}

	// The wait carries the actual outcome of the operation; dropping it reports failed power operations as
	// successful ones.
	return handleWait(op)
}

//export IncusRunXHost
func IncusRunXHost() {
	if os.Getenv("XDG_SESSION_TYPE") == "wayland" && !ranXHost {
		cmd := exec.Command("xhost", "+local:")
		_ = cmd.Run()
		ranXHost = true
	}
}

// IncusGetError returns the message stored by the last failed call, or NULL when there is none.
//
// The returned string stays owned by this library and is valid until the next call. The C++ side treats it as
// borrowed and never frees it, so the allocation of the previous call is released here; otherwise every failed
// operation leaks a string.
//
//export IncusGetError
func IncusGetError() *C.char {
	errorMutex.Lock()
	defer errorMutex.Unlock()

	if errorC != nil {
		C.free(unsafe.Pointer(errorC))
		errorC = nil
	}
	if errorG == "" {
		return nil
	}

	errorC = C.CString(errorG)
	return errorC
}

//export IncusCreateConnection
func IncusCreateConnection() C.char {
	conn, e := incus.ConnectIncusUnix("", nil)
	if e != nil {
		bConnected = false
		return setError(e.Error())
	}

	c = conn
	bConnected = true
	return 0
}

//export IncusDestroyConnection
func IncusDestroyConnection() {
	if !requireConnection() {
		return
	}

	bConnected = false
	c.Disconnect()
}

func IncusGetContainers() ([]api.Instance, error) {
	return c.GetInstances(api.InstanceTypeContainer)
}

//export IncusStartContainer
func IncusStartContainer(name *C.char) C.char {
	return updateContainerState(name, "start", false, false)
}

//export IncusStopContainer
func IncusStopContainer(name *C.char) C.char {
	return updateContainerState(name, "stop", true, true)
}

//export IncusRestartContainer
func IncusRestartContainer(name *C.char) C.char {
	return updateContainerState(name, "restart", true, true)
}

func getPulseSocketLocation() string {
	Home := os.Getenv("HOME")
	XdgRuntimeDir := os.Getenv("XDG_RUNTIME_DIR")
	PulseServer := os.Getenv("PULSE_SERVER")

	if XdgRuntimeDir != "" {
		if _, e := os.Stat(XdgRuntimeDir + "/pulse/native"); e == nil {
			return XdgRuntimeDir + "/pulse/native"
		}
	}

	if PulseServer != "" {
		unixLen := len("unix:")

		if len(PulseServer) > unixLen {
			if _, e := os.Stat(PulseServer[unixLen:]); e == nil {
				return PulseServer[unixLen:]
			}
		}
	}

	for key, val := range hardcodedPulseSockets {
		if (val & InternalPulseSocketAppendTypeHome) != 0 {
			if _, e := os.Stat(Home + key); e == nil {
				return Home + key
			}
		}
		if (val & InternalPulseSocketAppendTypeNone) != 0 {
			if _, e := os.Stat(key); e == nil {
				return key
			}
		}
	}

	return ""
}

//export IncusNewContainer
func IncusNewContainer(name *C.char, alias *C.char) C.char {
	if !requireConnection() {
		return setError(errNotConnected)
	}

	aliasStr := C.GoString(alias)

	d, e := incus.ConnectSimpleStreams("https://images.linuxcontainers.org", nil)
	if e != nil {
		return setError("Couldn't connect to the image server at https://images.linuxcontainers.org: " + e.Error())
	}

	aliasS, _, e := d.GetImageAlias(aliasStr)
	if e != nil {
		return setError("Couldn't resolve the image alias \"" + aliasStr + "\": " + e.Error())
	}

	image, _, e := d.GetImage(aliasS.Target)
	if e != nil {
		return setError("Couldn't fetch the image for alias \"" + aliasStr + "\": " + e.Error())
	}

	op, e := c.CopyImage(d, *image, nil)
	if e != nil {
		return setError("Couldn't copy the image for alias \"" + aliasStr + "\" to the local daemon: " + e.Error())
	}
	if r := handleWaitRemote(op); r != 0 {
		return r
	}

	pulseDir := getPulseSocketLocation()

	if pulseDir == "" {
		return setError(`Couldn't find the PulseAudio socket location. Please set the "PULSE_SERVER" environment variable to a location like "/pulse-native" or "$HOME/pulse-native"`)
	}

	req := api.InstancesPost{
		Name: C.GoString(name),
		Type: api.InstanceTypeContainer,
		Source: api.InstanceSource{
			Type:        "image",
			Fingerprint: image.Fingerprint,
		},
	}
	req.Config = map[string]string{
		"security.privileged":         "true",
		"security.nesting":            "true",
		"environment.PROTON_NO_ESYNC": "1",
		"environment.PULSE_SERVER":    "unix:/pulse-native",
		"environment.DISPLAY":         ":0",
	}

	if os.Getenv("XDG_SESSION_TYPE") == "wayland" {
		req.Config["environment.WAYLAND_DISPLAY"] = "wayland-0"
		req.Config["environment.QT_QPA_PLATFORM"] = "wayland"
		req.Config["environment.XDG_RUNTIME_DIR"] = "/home/ubuntu/1000"
		req.Config["environment.XDG_SESSION_TYPE"] = "wayland"
	}

	// The two identities below are genuinely different and were both hardcoded to 1000 before.
	//
	// "uid"/"gid" own the listening socket, which "bind: container" places inside the container, so they name
	// the container's "ubuntu" user - the first account the installation script creates, which lands on 1000
	// regardless of who runs the host.
	//
	// "security.uid"/"security.gid" are the identity the proxy drops to on the host in order to connect to the
	// host's PulseAudio and X11 sockets, so they have to be the host user's. Those two only coincided for a
	// user who happened to be uid 1000, and audio and X11 passthrough broke for everyone else.
	hostUID := strconv.Itoa(os.Getuid())
	hostGID := strconv.Itoa(os.Getgid())

	req.Devices = map[string]map[string]string{
		"mygpu": {
			"type": "gpu",
		},
		"PASocket1": {
			"bind":         "container",
			"connect":      "unix:" + pulseDir,
			"gid":          containerUserID,
			"listen":       "unix:/pulse-native",
			"mode":         "0777",
			"security.gid": hostGID,
			"security.uid": hostUID,
			"type":         "proxy",
			"uid":          containerUserID,
		},
		"X0": {
			"bind":         "container",
			"connect":      "unix:/tmp/.X11-unix/X0",
			"gid":          containerUserID,
			"listen":       "unix:/tmp/.X11-unix/X0",
			"mode":         "0777",
			"security.gid": hostGID,
			"security.uid": hostUID,
			"type":         "proxy",
			"uid":          containerUserID,
		},
		// The host's XDG_RUNTIME_DIR, mounted where the container's environment.XDG_RUNTIME_DIR points
		"xdgruntime": {
			"type":   "disk",
			"source": "/run/user/" + hostUID,
			"path":   containerRuntimeDir,
		},
	}

	nop, e := c.CreateInstance(req)
	if e != nil {
		return setError(e.Error())
	}
	if r := handleWait(nop); r != 0 {
		return r
	}

	return IncusStartContainer(name)
}

//export IncusDeleteContainer
func IncusDeleteContainer(name *C.char) C.char {
	if !requireConnection() {
		return setError(errNotConnected)
	}

	str := C.GoString(name)
	// Stopping an already stopped container succeeds, so any failure here is a real one and has already
	// stored its own message.
	if IncusStopContainer(name) != 0 {
		return -1
	}

	op, e := c.DeleteInstance(str)
	if e != nil {
		return setError(e.Error())
	}

	return handleWait(op)
}

//export IncusExec
func IncusExec(name *C.char, command *C.char, bWait C.char) C.char {
	if !requireConnection() {
		return setError(errNotConnected)
	}

	str := C.GoString(name)
	container, e := getContainerHandle(name)
	if e < 0 {
		return setError("Error getting container with the following name: " + str + "; Error code: " + strconv.Itoa(e))
	}

	if !container.IsActive() {
		return setError("Couldn't exec on container that is not active!")
	}

	cmd := C.GoString(command)
	cmds := strings.Split(cmd, "{{b}}")

	op, e2 := c.ExecInstance(str, api.InstanceExecPost{
		Command:     cmds,
		WaitForWS:   true,
		Interactive: false,
		Environment: map[string]string{},
		Width:       800,
		Height:      600,
	}, &incus.InstanceExecArgs{
		Stdin:  os.Stdin,
		Stdout: os.Stdout,
		Stderr: os.Stderr,
	})
	if e2 != nil {
		return setError(e2.Error())
	}
	if bWait != 0 {
		return handleWait(op)
	}

	return 0
}

//export IncusPushFile
func IncusPushFile(name *C.char, path *C.char, file *C.char) C.char {
	if !requireConnection() {
		return setError(errNotConnected)
	}

	str := C.GoString(name)
	fl := C.GoString(file)

	f, e := os.Open(fl)
	if e != nil {
		return setError("Couldn't read file data. File: " + fl + "; Error: " + e.Error())
	}
	defer f.Close()

	e = c.CreateInstanceFile(str, C.GoString(path), incus.InstanceFileArgs{
		Content:   io.ReadSeeker(f),
		UID:       0,    // Root
		GID:       0,    // Root
		Mode:      0775, // -rwxrwxr-x, the pushed scripts are meant to be executed in the container
		Type:      "file",
		WriteMode: "overwrite",
	})
	if e != nil {
		return setError(e.Error())
	}
	return 0
}

// IncusGetState reports whether the container is running.
//
// It returns one of the containerState* codes: running, stopped, missing when the daemon has no container by
// that name, and unknown when it couldn't be asked at all. A container listed in the config but absent from the
// daemon is an ordinary situation - the config is written by this application and the containers can be removed
// behind its back - and it used to be indistinguishable from a stopped container.
//
// Unlike every other exported function this one deliberately does not store an error message: it is polled by
// the UI thread on every frame and would otherwise overwrite the message that a worker thread is about to
// report to the user.
//
//export IncusGetState
func IncusGetState(name *C.char) C.char {
	if !requireConnection() {
		return containerStateUnknown
	}

	containers, e := IncusGetContainers()
	if e != nil {
		return containerStateUnknown
	}

	str := C.GoString(name)
	for _, container := range containers {
		if container.Name == str {
			if container.IsActive() {
				return containerStateRunning
			}
			return containerStateStopped
		}
	}
	return containerStateMissing
}

func main() {
}
