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

func TestServiceBundleTree(t *testing.T) {
	dir := uint16(types.DT_DIR)
	v := modelVolume{dirs: map[uint64][]apfs.Entry{
		1: {{Name: "A.plugin", Type: dir, ID: 2}, {Name: "Alias", Type: uint16(types.DT_LNK)}},
		2: {regular("A", 4), {Name: "_CodeSignature", Type: dir, ID: 3}},
		3: {regular("CodeResources", 5)},
	}}
	var out bytes.Buffer
	if err := listFilesBelow(v, "Library/Plugins", &out); err != nil ||
		out.String() != "Library/Plugins/A.plugin/A\nLibrary/Plugins/A.plugin/_CodeSignature/CodeResources\n" {
		t.Fatal(err, out.String())
	}
	if listFilesBelow(v, "../Plugins", &out) == nil {
		t.Fatal("accepted unsafe base")
	}
	v.dirs[3] = []apfs.Entry{{Name: "cycle", Type: dir, ID: 1}}
	if listFilesBelow(v, "Plugins", &out) == nil {
		t.Fatal("accepted directory cycle")
	}
}

func TestModelInventory(t *testing.T) {
	dir := uint16(types.DT_DIR)
	v := modelVolume{dirs: map[uint64][]apfs.Entry{
		1: {{Name: "FinanceKit.framework", Type: dir, ID: 2}, regular("Ignore.mom", 4)},
		2: {{Name: "Finance.momd", Type: dir, ID: 3}, regular("Upgrade.cdm", 5),
			regular("default_factors_TEST_fbs.bin", 9), regular("default_factors__fbs.bin", 10),
			regular("other_fbs.bin", 11), regular("Icon.png", 6), {Name: "Alias.mom", Type: uint16(types.DT_LNK)}},
		3: {regular("Model.mom", 7), regular("VersionInfo.plist", 8)},
	}}
	var out bytes.Buffer
	want := "FinanceKit.framework/Finance.momd/Model.mom\nFinanceKit.framework/Finance.momd/VersionInfo.plist\nFinanceKit.framework/Upgrade.cdm\nFinanceKit.framework/default_factors_TEST_fbs.bin\n"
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
