use std::collections::{BTreeMap, BTreeSet};
use std::path::PathBuf;

use anyhow::{Result, ensure};
use serde::Deserialize;

use crate::Platform;
use crate::session::validate_bundle_id;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Catalog {
    #[serde(default)]
    pub services: BTreeMap<String, Service>,
    pub apps: BTreeMap<String, App>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct App {
    pub program: PathBuf,
    #[serde(default)]
    pub args: Vec<String>,
    #[serde(default)]
    pub requires: Vec<String>,
    #[serde(default)]
    pub jobs: Vec<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Service {
    pub program: PathBuf,
    #[serde(default)]
    pub args: Vec<String>,
    pub timeout_ms: Option<u32>,
}

impl Catalog {
    pub fn validate(&self, platform: Platform) -> Result<()> {
        ensure!(!self.apps.is_empty(), "empty application catalog");
        let mut names = BTreeSet::new();
        for name in self.services.keys().chain(self.apps.keys()) {
            validate_bundle_id(name)?;
            ensure!(
                name.len() < 128
                    && !name.starts_with('.')
                    && !name.ends_with('.')
                    && names.insert(name.to_ascii_lowercase()),
                "invalid or conflicting worker name {name}"
            );
        }
        if platform == Platform::Ios {
            ensure!(
                self.services.len() <= 16 && self.apps.len() <= 32,
                "catalog exceeds the iOS bridge capacity"
            );
        }
        for (name, service) in &self.services {
            ensure!(service.timeout_ms != Some(0), "zero timeout for {name}");
            ensure!(
                !service.program.as_os_str().is_empty(),
                "missing program for {name}"
            );
            if platform == Platform::Ios {
                ensure!(
                    name != "com.apple" && !name.starts_with("com.apple."),
                    "reserved system service {name}"
                );
            }
        }
        for (name, app) in &self.apps {
            ensure!(
                !app.program.as_os_str().is_empty(),
                "missing program for {name}"
            );
            let mut seen = BTreeSet::new();
            for dep in &app.requires {
                ensure!(
                    self.services.contains_key(dep),
                    "unknown service {dep} for {name}"
                );
                ensure!(seen.insert(dep), "duplicate service {dep} for {name}");
            }
            for label in &app.jobs {
                ensure!(platform == Platform::Macos, "system jobs require macOS");
                validate_bundle_id(label)?;
                ensure!(
                    !label.starts_with('.') && !label.ends_with('.'),
                    "invalid job {label}"
                );
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn validate_every_grant_before_boot() {
        let mut spec = json!({
            "services":{"org.test.echo":{"program":"listener"}},
            "apps":{"app":{"program":"editor","requires":["org.test.echo"]}}
        });
        let valid = |value: &serde_json::Value, platform| {
            serde_json::from_value::<Catalog>(value.clone())
                .unwrap()
                .validate(platform)
                .is_ok()
        };
        assert!(valid(&spec, Platform::Ios));
        spec["apps"]["app"]["jobs"] = json!(["org.test.job"]);
        assert!(!valid(&spec, Platform::Ios));
        assert!(valid(&spec, Platform::Macos));
        spec["apps"]["app"]["jobs"] = json!(["../bad"]);
        assert!(!valid(&spec, Platform::Macos));
        spec["apps"]["app"]["jobs"] = json!([]);
        for dependencies in [
            json!(["unknown"]),
            json!(["org.test.echo", "org.test.echo"]),
        ] {
            spec["apps"]["app"]["requires"] = dependencies;
            assert!(!valid(&spec, Platform::Ios));
        }
        spec["apps"]["app"]["requires"] = json!([]);
        for name in ["com.apple.notifyd", "APP", "../other", "."] {
            let mut bad = spec.clone();
            bad["services"][name] = json!({"program":"listener"});
            assert!(!valid(&bad, Platform::Ios));
        }
    }
}
