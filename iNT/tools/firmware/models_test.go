// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"testing"

	apfs "github.com/blacktop/go-apfs"
	"github.com/blacktop/go-apfs/types"
)

type modelVolume struct {
	sampleDir
	dirs map[uint64][]apfs.Entry
}

func (v modelVolume) ReadDirID(id uint64) ([]apfs.Entry, error) { return v.dirs[id], nil }

func TestModelInventory(t *testing.T) {
	dir := uint16(types.DT_DIR)
	v := modelVolume{dirs: map[uint64][]apfs.Entry{
		1: {{Name: "FinanceKit.framework", Type: dir, ID: 2}, regular("Ignore.mom", 4)},
		2: {{Name: "Finance.momd", Type: dir, ID: 3}, regular("Upgrade.cdm", 5),
			regular("Icon.png", 6), {Name: "Alias.mom", Type: uint16(types.DT_LNK)}},
		3: {regular("Model.mom", 7), regular("VersionInfo.plist", 8)},
	}}
	var out bytes.Buffer
	want := "FinanceKit.framework/Finance.momd/Model.mom\nFinanceKit.framework/Finance.momd/VersionInfo.plist\nFinanceKit.framework/Upgrade.cdm\n"
	if err := listModels(v, "Frameworks", &out); err != nil || out.String() != want {
		t.Fatal(err, out.String())
	}
	for _, name := range []string{"model.MOM", "../escape", "bad\nname"} {
		v.dirs[3][1] = regular(name, 8)
		if listModels(v, "Frameworks", &out) == nil {
			t.Fatal(name)
		}
	}
}
