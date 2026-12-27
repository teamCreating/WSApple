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
	root, err := r.Lookup(base)
	if err != nil {
		return err
	}
	if root.Type != uint16(types.DT_DIR) {
		return fmt.Errorf("expected framework collection: %s", base)
	}
	var walk func(uint64, string, int) error
	walk = func(id uint64, prefix string, depth int) error {
		entries, err := r.ReadDirID(id)
		if err != nil {
			return err
		}
		seen := make(map[string]bool)
		for _, e := range entries {
			ext := path.Ext(e.Name)
			dir := e.Type == uint16(types.DT_DIR)
			if dir {
				if !(depth == 0 && ext == ".framework" || depth == 1 && ext == ".momd") {
					continue
				}
			} else if e.Type != uint16(types.DT_REG) || depth == 0 ||
				(depth == 1 && ext != ".mom" && ext != ".omo" && ext != ".cdm") {
				continue
			}
			key := strings.ToUpper(e.Name)
			if !validFilename(e.Name) || seen[key] || dir && ext == e.Name {
				return fmt.Errorf("unsafe or duplicate model path %q", prefix+e.Name)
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
	return walk(root.ID, "", 0)
}
