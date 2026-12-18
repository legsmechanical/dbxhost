// schwung-manager/service_paths.go
//
// The two pieces of upstream's manager the service code needs and this fork's
// manager does not otherwise carry (it has no module installer and no boot
// targets): the list of folders a module can be installed into, and the
// boot-target exec check, which a service's exec goes through unchanged.
package main

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"syscall"
)

// serviceInstallSubdirs is upstream's installSubdirs: every folder under
// modules/ a module can be installed into. A service is found in exactly the
// folders stock's manager scans, so both managers agree on what is installed
// and on when a folder name appears twice.
var serviceInstallSubdirs = []string{
	"sound_generators", "audio_fx", "midi_fx",
	"utilities", "overtake", "tools", "other",
}

// serviceInstallDirs is upstream's moduleInstallDirs: the bare modules/ root
// and each install folder.
func serviceInstallDirs(basePath string) []string {
	dirs := []string{filepath.Join(basePath, "modules")}
	for _, sub := range serviceInstallSubdirs {
		dirs = append(dirs, filepath.Join(basePath, "modules", sub))
	}
	return dirs
}

// resolvePayloadExec turns a declared relative exec into an absolute path
// inside payloadDir, or refuses; it makes the file executable if it is not.
func resolvePayloadExec(field, payloadDir, exec string) (string, error) {
	return resolvePayloadExecMode(field, payloadDir, exec, true)
}

// checkPayloadExec is resolvePayloadExec without the chmod: it changes
// nothing on disk, for paths that only read (listing services, page views).
func checkPayloadExec(field, payloadDir, exec string) (string, error) {
	return resolvePayloadExecMode(field, payloadDir, exec, false)
}

func resolvePayloadExecMode(field, payloadDir, exec string, fixMode bool) (string, error) {
	if exec == "" {
		return "", fmt.Errorf("%s: must not be empty", field)
	}
	if filepath.IsAbs(exec) {
		return "", fmt.Errorf("%s %q: must be relative to the payload directory", field, exec)
	}
	cleaned := filepath.Clean(exec)
	if cleaned == ".." || strings.HasPrefix(cleaned, ".."+string(filepath.Separator)) {
		return "", fmt.Errorf("%s %q: must not leave the payload directory", field, exec)
	}
	abs := filepath.Join(payloadDir, cleaned)

	// Symlink-aware containment: resolve both sides before comparing, so a
	// symlink inside the module cannot point the exec at /bin/sh.
	realDir, err := filepath.EvalSymlinks(payloadDir)
	if err != nil {
		return "", fmt.Errorf("%s %q: payload directory unreadable: %w", field, exec, err)
	}
	realExec, err := filepath.EvalSymlinks(abs)
	if err != nil {
		return "", fmt.Errorf("%s %q: not found after extraction", field, exec)
	}
	if realExec != realDir && !strings.HasPrefix(realExec, realDir+string(filepath.Separator)) {
		return "", fmt.Errorf("%s %q: resolves outside the payload directory", field, exec)
	}

	info, err := os.Stat(realExec)
	if err != nil {
		return "", fmt.Errorf("%s %q: not found after extraction", field, exec)
	}
	if info.IsDir() {
		return "", fmt.Errorf("%s %q: is a directory", field, exec)
	}
	if fixMode && info.Mode().Perm()&0o111 == 0 {
		if err := chmodExecNoFollow(realExec); err != nil {
			return "", fmt.Errorf("%s %q: not executable and chmod failed: %w", field, exec, err)
		}
	}
	// What is stored is the RESOLVED path, re-anchored on the caller's
	// payloadDir, exactly as upstream's manager stores it: a record names
	// this path, so both managers must spell it the same way.
	rel, err := filepath.Rel(realDir, realExec)
	if err != nil {
		return "", fmt.Errorf("%s %q: cannot be resolved inside the payload directory: %w", field, exec, err)
	}
	return filepath.Join(payloadDir, rel), nil
}

// chmodExecNoFollow makes one FILE executable, never whatever a symlink at
// that path points to: the check and the change apply to the same object.
func chmodExecNoFollow(path string) error {
	f, err := os.OpenFile(path, os.O_RDONLY|syscall.O_NOFOLLOW, 0)
	if err != nil {
		return err
	}
	defer f.Close()
	return f.Chmod(0o755)
}
