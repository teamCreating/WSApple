// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"fmt"
	"io"
	"path"
	"strings"

	"github.com/blacktop/go-apfs/types"
)

// Scan one APFS volume once per collection. Only descend into frameworks
// and compiled model directories, never aliases or unrelated resources.
func listModels(r volumeReader, base string, out io.Writer) error {
	return listTree(r, base, out, "", func(depth int, name string, dir bool) bool {
		ext := path.Ext(name)
		if dir {
			return depth == 0 && ext == ".framework" || depth == 1 && ext == ".momd"
		}
		// Trial reads per-namespace defaults beside cached framework images.
		factors := strings.HasPrefix(name, "default_factors_") && strings.HasSuffix(name, "_fbs.bin") &&
			len(name) > len("default_factors__fbs.bin")
		return depth == 2 || depth == 1 && (ext == ".mom" || ext == ".omo" || ext == ".cdm" || factors)
	})
}

func listFilesBelow(r volumeReader, base string, out io.Writer) error {
	for _, name := range strings.Split(base, "/") {
		if !validFilename(name) {
			return fmt.Errorf("unsafe directory %q", base)
		}
	}
	return listTree(r, base, out, base+"/", nil)
}

func listTree(r volumeReader, base string, out io.Writer, prefix string, include func(int, string, bool) bool) error {
	root, err := r.Lookup(base)
	if err != nil {
		return err
	}
	if root.Type != uint16(types.DT_DIR) {
		return fmt.Errorf("expected APFS directory: %s", base)
	}
	visited := make(map[uint64]bool)
	var walk func(uint64, string, int) error
	walk = func(id uint64, prefix string, depth int) error {
		if depth > 32 || visited[id] {
			return fmt.Errorf("deep or repeated directory %q", prefix)
		}
		visited[id] = true
		entries, err := r.ReadDirID(id)
		if err != nil {
			return err
		}
		seen := make(map[string]bool)
		for _, e := range entries {
			dir := e.Type == uint16(types.DT_DIR)
			if !dir && e.Type != uint16(types.DT_REG) || include != nil && !include(depth, e.Name, dir) {
				continue
			}
			key := strings.ToUpper(e.Name)
			if !validFilename(e.Name) || seen[key] || include != nil && dir && path.Ext(e.Name) == e.Name {
				return fmt.Errorf("unsafe or duplicate path %q", prefix+e.Name)
			}
			seen[key] = true
			if dir {
				if err := walk(e.ID, prefix+e.Name+"/", depth+1); err != nil {
					return err
				}
			} else if _, err := fmt.Fprintln(out, prefix+e.Name); err != nil {
				return err
			}
		}
		return nil
	}
	return walk(root.ID, prefix, 0)
}
