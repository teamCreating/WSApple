use super::*;
use crate::{fixtures, session::Environment};
use sha2::Digest;

#[test]
fn rejects_unknown_or_mixed_ipsw_families() {
    for (products, expected) in [
        (vec!["iPhone14,7", "iPad14,1"], Some(Platform::Ios)),
        (vec!["MacBookAir10,1", "Mac14,1"], Some(Platform::Macos)),
        (vec!["AppleTV14,1"], None),
        (vec!["MacBookAir10,1", "iPhone14,7"], None),
        (vec![], None),
    ] {
        let manifest = BuildManifest {
            supported_product_types: products.into_iter().map(String::from).collect(),
            product_version: "1".into(),
            product_build_version: "1A1".into(),
        };
        assert_eq!(manifest.platform().ok(), expected);
    }
}

#[test]
fn never_populates_the_source_or_overwrites_a_previous_install() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("source");
    fixtures::ios(&source)?;
    let inside = source.join("nested/out");
    assert!(prepare(&source, &inside, None, None).is_err());
    assert!(!source.join("nested").exists());

    let out = tmp.path().join("workspace");
    let fw = prepare(&source, &out, None, None)?;
    let marker = fw.default_data.join("marker");
    fs::write(&marker, "previous")?;
    assert!(prepare(&source, &out, None, None).is_err());
    assert_eq!(fs::read_to_string(marker)?, "previous");
    let cache = &fw.firmware.caches[1].path;
    fs::OpenOptions::new()
        .write(true)
        .open(cache)?
        .set_len(4096)?;
    let other = tmp.path().join("other");
    let err = prepare(&source, &other, None, None).unwrap_err();
    assert!(format!("{err:#}").contains("dyld_shared_cache_arm64e.01"));
    assert!(!other.exists());
    assert_eq!(fs::read_dir(tmp.path())?.count(), 2);
    Ok(())
}

#[test]
fn macos_workspace_preserves_cli_scope_on_reopen() -> Result<()> {
    use wsm_fwprep::manifest::PrepManifest;

    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("runtime");
    macos::fixture(&source)?;
    let full = tmp.path().join("full");
    prepare(&source, &full, None, None)?;
    assert!(!Workspace::open(&full)?.firmware.phase2_cli);

    let path = source.join("manifest.json");
    let mut manifest = PrepManifest::read_from_file(&path)?;
    manifest.phase2_cli = true;
    manifest.write_to_file(&path)?;
    assert!(Workspace::open(&full).is_err());

    let cli = tmp.path().join("cli");
    prepare(&source, &cli, None, None)?;
    assert!(Workspace::open(&cli)?.firmware.phase2_cli);
    manifest.phase2_cli = false;
    manifest.write_to_file(&path)?;
    assert!(Workspace::open(&cli).is_err());
    Ok(())
}

#[test]
fn old_temporary_cleanup_cannot_reach_new_or_persistent_data() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("runtime");
    macos::fixture(&source)?;
    let out = tmp.path().join("workspace");
    let ws = prepare(&source, &out, None, None)?;
    let original = source.join("Data/Users/wsm/Documents/existing");
    fs::write(&original, "source")?;
    let settings = ws
        .default_data
        .join("Library/Preferences/com.apple.windowserver.plist");
    fs::write(&settings, "customized")?;
    let isolated = ws.select(Environment::Isolated("book".into()), None)?;
    assert!(!isolated.data.join("Users/wsm/Documents/existing").exists());
    let old = ws.select(Environment::Temporary, None)?;
    let next = ws.select(Environment::Temporary, None)?;
    assert_ne!(old.data, next.data);
    let old_path = old.data.clone();
    fs::write(old_path.join("note"), "old")?;
    assert!(!next.data.join("note").exists());
    fs::write(next.data.join("note"), "new")?;
    drop(old);
    assert!(!old_path.exists());
    assert_eq!(fs::read_to_string(next.data.join("note"))?, "new");
    let reopened = Workspace::open(&out)?;
    assert_eq!(
        reopened.select(Environment::Default, None)?.data,
        ws.default_data
    );
    assert_eq!(fs::read_to_string(&settings)?, "customized");
    assert_eq!(fs::read_to_string(original)?, "source");
    assert!(isolated.data.is_dir());
    Ok(())
}

#[test]
fn ios_container_identity_and_named_environment_are_independent() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("system");
    fixtures::ios(&source)?;
    let ws = prepare(&source, &tmp.path().join("out"), None, None)?;
    for invalid in [None, Some(""), Some("../other")] {
        assert!(
            ws.select(Environment::Default, invalid.map(String::from))
                .is_err()
        );
    }
    let app = Some("org.test.one".to_owned());
    let first = ws.select(Environment::Default, app.clone())?;
    let other = ws.select(Environment::Default, Some("org.test.two".into()))?;
    assert_eq!(first.data, other.data);
    assert_ne!(first.home, other.home);
    let isolated = ws.select(Environment::Isolated("../default".into()), app.clone())?;
    assert!(isolated.data.starts_with(ws.environments.join("isolated")));
    assert_ne!(isolated.data, first.data);
    let home = first.home.as_ref().unwrap();
    fs::write(home.join("Documents/marker"), "saved")?;
    fs::remove_dir(home.join("Library/Caches"))?;
    let next = ws.select(Environment::Default, app)?;
    assert_eq!(first.home, next.home);
    assert!(home.join("Library/Caches").is_dir());
    assert_eq!(fs::read_to_string(home.join("Documents/marker"))?, "saved");
    Ok(())
}

#[cfg(windows)]
#[test]
fn accepts_a_case_variant_of_the_same_windows_workspace() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("system");
    fixtures::ios(&source)?;
    let ws = prepare(&source, &tmp.path().join("Workspace"), None, None)?;
    let reopened = Workspace::open(&tmp.path().join("workspace"))?;
    assert_eq!(reopened.default_data, ws.default_data);
    Ok(())
}

#[test]
fn windows_share_the_installed_program_but_use_the_selected_home() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("system");
    fixtures::ios(&source)?;
    let root = tmp.path().join("workspace");
    let ws = prepare(&source, &root, None, None)?;
    let app = "org.test.notes";
    let apps = root.join("Apps");
    let first = ws.select(Environment::Default, Some(app.into()))?;
    let home = first.home.as_ref().unwrap();
    let install = apps.join(home.parent().unwrap().file_name().unwrap());
    assert!(ws.ios_installation(app).is_err());
    fs::create_dir_all(&install)?;
    fs::write(install.join("current.json"), b"{}")?;
    assert_eq!(ws.ios_installation(app)?, install);
    assert!(ws.ios_installation("org.other").is_err());
    let second = ws.select(Environment::Isolated("private".into()), Some(app.into()))?;
    let fresh = ws.select(Environment::Temporary, Some(app.into()))?;
    for session in [&first, &second, &fresh] {
        let command =
            session.window_command(Path::new("python"), None, None, Default::default(), false)?;
        let args: Vec<_> = command.get_args().collect();
        let option = |name: &str| args[args.iter().position(|&arg| arg == name).unwrap() + 1];
        assert_eq!(option("--library"), apps);
        assert_eq!(option("--data-home"), session.home.as_deref().unwrap());
        assert_eq!(option("--sysroot"), source);
        assert_eq!(option("--network"), "off");
        assert_eq!(option("--"), app);
        assert!(!args.iter().any(|&arg| arg == "--trace"));
        for flag in ["--window", "--reuse-window", "--auto-uikit"] {
            assert!(args.iter().any(|&arg| arg == flag));
        }
    }
    for (network, name) in [
        (session::WindowNetwork::Loopback, "loopback"),
        (session::WindowNetwork::Client, "client"),
    ] {
        let command = first.window_command(Path::new("python"), None, None, network, false)?;
        let args: Vec<_> = command.get_args().collect();
        let modes: Vec<_> = args
            .windows(2)
            .filter(|pair| pair[0] == "--network")
            .map(|pair| pair[1])
            .collect();
        assert_eq!(modes, [name]);
    }
    assert_ne!(first.home, second.home);
    assert_ne!(second.home, fresh.home);
    assert!(!install.join("data").exists());
    Ok(())
}

#[test]
fn activation_lookup_only_returns_existing_persistent_app_homes() -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("system");
    fixtures::ios(&source)?;
    let root = tmp.path().join("workspace");
    let ws = prepare(&source, &root, None, None)?;
    let app = "org.test.activation";
    let app_key = format!("{:x}", sha2::Sha256::digest(app.as_bytes()));
    let install = root.join("Apps").join(app_key);
    fs::create_dir_all(&install)?;
    fs::write(install.join("current.json"), b"{}")?;
    assert!(Workspace::activation_home(&root, &Environment::Default, app)?.is_none());
    assert!(
        Workspace::activation_home(&root, &Environment::Isolated("named".into()), app)?.is_none()
    );

    let session = ws.select(Environment::Default, Some(app.into()))?;
    let home = session.home.as_ref().unwrap();
    assert_eq!(
        Workspace::activation_home(&root, &Environment::Default, app)?.as_deref(),
        Some(home.as_path())
    );
    drop(session);

    let isolated = ws.select(Environment::Isolated("named".into()), Some(app.into()))?;
    assert_eq!(
        Workspace::activation_home(&root, &Environment::Isolated("named".into()), app)?.as_deref(),
        isolated.home.as_deref()
    );
    assert_ne!(
        isolated.home,
        Workspace::activation_home(&root, &Environment::Default, app)?
    );
    assert!(Workspace::activation_home(&root, &Environment::Temporary, app)?.is_none());
    assert!(Workspace::activation_home(&root, &Environment::Default, "../escape").is_err());
    Ok(())
}

#[cfg(windows)]
#[test]
fn junction_cannot_redirect_writable_data_to_firmware() -> Result<()> {
    use std::process::Command;
    let tmp = tempfile::tempdir()?;
    let source = tmp.path().join("system");
    fixtures::ios(&source)?;
    let ws = prepare(&source, &tmp.path().join("out"), None, None)?;
    let status = Command::new("pwsh").args(["-NoProfile", "-NonInteractive", "-Command",
        "$ErrorActionPreference = 'Stop'; New-Item -ItemType Junction -Path $env:LINK_PATH -Target $env:LINK_TARGET | Out-Null"])
        .env("LINK_PATH", ws.environments.join("isolated"))
        .env("LINK_TARGET", &source).status()?;
    assert!(status.success());
    assert!(
        ws.select(
            Environment::Isolated("test".into()),
            Some("org.example".into())
        )
        .is_err()
    );
    assert_eq!(fs::read_dir(&source)?.count(), 2);
    Ok(())
}
