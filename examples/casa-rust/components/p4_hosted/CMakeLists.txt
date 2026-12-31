# Only the dependencies of the P4 (idf_component.yml): its Wi-Fi comes from the board's C6 over ESP-Hosted, and
# esp_wifi_remote turns the usual esp_wifi calls into calls to the C6, so esp-idf-svc's EspWifi works on it (F1 T3.2).
# No source: an empty component that only carries the manifest, as esp-idf-sys honours the extra components of the
# root crate (Cargo.toml) and has no per-target dependency of its own.
idf_component_register()
