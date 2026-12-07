//! Shared application state for the three QML controllers.
//!
//! ## Why this exists
//!
//! The Qt front-end used to be one `AppController` object with ~70 properties and ~35
//! invokables. Every feature widened it, and any background result had to be delivered
//! through that single object. The state now lives here, behind a Qt-GUI-thread-only
//! `RefCell`, and three small controllers expose disjoint slices of it:
//!
//! | Controller              | Owns                                                        |
//! |-------------------------|-------------------------------------------------------------|
//! | `TelemetryController`   | auth, CGM snapshot, display strings, analytics, tray sync    |
//! | `SettingsController`    | preferences, window/overlay, upater, diagnostics (log)       |
//! | `MedicationsController` | medication schedule, dose log                                |
//!
//! ## Threading contract (important for future agents)
//!
//! * [`with_state`] **must only be called from the Qt GUI thread.** All cxx-qt invokables and
//!   property setters run there, and every background task funnels results back with
//!   `qt_thread().queue(...)`, which also runs there.
//! * Never hold a `with_state` borrow across a call that can re-enter (e.g. do not call a
//!   `sync()` method inside a `with_state` closure). Clone the values out first.
//! * Cross-controller refresh is pull-based: `Main.qml` runs `sync()` on the controllers from
//!   a timer, and each controller only pushes a property when its value actually changed.

use std::cell::RefCell;
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, OnceLock};

use crate::analytics::GlucoseHistoryStore;
use crate::crypto::StoredCredentials;
use crate::medications::MedicationStore;
use crate::models::{AlertKind, GlucoseSnapshot};

pub struct AppState {
    // ---- telemetry ----
    pub logged_in: bool,
    pub busy: bool,
    pub status_message: String,
    pub error_message: String,
    pub username: String,
    pub patient_name: String,
    pub patient_id: String,
    pub glucose_display: String,
    pub glucose_mg_dl: f64,
    pub result_unit: String,
    pub trend_arrow: i32,
    pub trend_symbol: String,
    pub trend_description: String,
    pub range_status_label: String,
    pub range_color_hex: String,
    pub target_range_display: String,
    pub target_low_mg_dl: f64,
    pub target_high_mg_dl: f64,
    pub last_updated: String,
    pub graph_points_json: String,
    pub reading_age_display: String,
    pub reading_stale: bool,
    pub alerts_snoozed: bool,
    pub snooze_until_display: String,
    /// Epoch of the most recent successful CGM fetch (drives the fail-closed staleness clock).
    pub last_successful_fetch_epoch: Option<i64>,
    /// Epoch of the last encrypted-history write; throttles the vault rewrite.
    pub last_history_persist_epoch: i64,
    pub stats_window: String,
    pub ea1c_headline: String,
    pub ea1c_subline: String,
    pub ea1c_display: String,
    pub gmi_display: String,
    pub tir_display: String,
    pub accessible_summary: String,
    pub sensor_status_display: String,
    pub sensor_serial: String,
    pub sensor_in_warmup: bool,
    pub sensor_expiring_soon: bool,
    pub last_sensor_expiry_alert_epoch: i64,
    pub snooze_until_epoch: i64,
    pub snooze_updated_at_epoch: i64,
    pub last_alert: Option<(AlertKind, i64)>,
    pub desktop_active: bool,
    pub alerts_paused_inactive: bool,
    pub desktop_was_suppressed: bool,
    pub post_resume_refresh_grace_until_epoch: i64,
    pub snapshot: GlucoseSnapshot,
    pub creds: Option<StoredCredentials>,
    pub glucose_history: GlucoseHistoryStore,
    pub history_vault_load_failed: bool,
    pub meds_vault_load_failed: bool,
    pub active_refresh: Option<u64>,
    pub refresh_seq: u64,
    pub login_in_flight: bool,
    pub session_generation: u64,

    // ---- settings ----
    pub country: String,
    pub language: String,
    pub theme_mode: String,
    pub ui_zoom_percent: i32,
    pub high_contrast_mode: bool,
    pub window_mode: String,
    pub overlay_visible: bool,
    pub overlay_only_mode: bool,
    pub overlay_on_all_desktops: bool,
    pub overlay_dark_theme: bool,
    pub overlay_opacity_percent: i32,
    pub overlay_screen_name: String,
    pub overlay_x: i32,
    pub overlay_y: i32,
    pub overlay_width: i32,
    pub overlay_height: i32,
    pub window_screen_name: String,
    pub window_x: i32,
    pub window_y: i32,
    pub window_width: i32,
    pub window_height: i32,
    pub show_glucose_in_tray_icon: bool,
    pub show_glucose_in_tray_tooltip: bool,
    pub tray_only_relevant_out_of_range: bool,
    pub autostart_enabled: bool,
    pub start_minimized: bool,
    pub poll_interval_seconds: i32,
    pub bring_to_front_enabled: bool,
    pub flash_window_enabled: bool,
    pub audio_alert_enabled: bool,
    pub use_custom_sound: bool,
    pub custom_sound_path: String,
    pub override_threshold: bool,
    pub custom_target_low: f64,
    pub custom_target_high: f64,
    pub credentials_encrypted: bool,
    pub remember_password: bool,
    pub credentials_vault_path: String,
    pub data_source: String,
    pub ha_url: String,
    pub ha_sensor_entity_id: String,
    pub ha_discovered_patients_json: String,
    pub ha_token_configured: bool,
    pub ha_sync_medications: bool,
    pub ha_sync_snooze: bool,
    pub sensor_expiry_alert_hours: i32,
    pub urgent_low_mg_dl: f64,
    pub alert_repeat_minutes: i32,
    pub stale_after_minutes: i32,
    pub alert_on_stale: bool,
    pub pause_alerts_when_desktop_inactive: bool,
    pub desktop_idle_minutes: i32,
    pub check_updates_on_startup: bool,
    pub update_available: bool,
    pub latest_version: String,
    pub update_url: String,
    pub update_download_url: String,
    pub update_status_message: String,
    pub checking_for_updates: bool,
    pub installing_update: bool,
    pub last_notified_update_version: String,
    pub last_update_check_epoch: i64,
    pub event_log_json: String,
    pub event_log_count: i32,

    // ---- medications ----
    pub medication_store: MedicationStore,
    pub medication_last_notified: HashMap<String, i64>,
    pub medications_json: String,
    pub medication_doses_json: String,
    pub graph_doses_json: String,
    pub medications_summary: String,
    pub medications_count: i32,
    pub medication_doses_count: i32,

    // ---- constants / caches ----
    pub app_version: String,
    pub base_settings: crate::models::AppSettings,
    pub last_event_log_seq: u64,
    pub last_graph_markers_key: String,
}

impl Default for AppState {
    fn default() -> Self {
        let settings = crate::models::load_default_settings();
        let unit = settings.result_unit.clone();
        let now = chrono::Utc::now().timestamp();
        let (glucose_history, history_vault_load_failed) =
            match crate::analytics::try_load_default_glucose_history() {
                Ok(store) => (store, false),
                Err(e) => {
                    crate::event_log::log_error(
                        "CRYPTO",
                        format!(
                            "Could not open glucose history vault (refusing to overwrite vault on disk): {e}"
                        ),
                    );
                    (GlucoseHistoryStore::default(), true)
                }
            };
        let (medication_store, meds_vault_load_failed) =
            match crate::medications::try_load_default_medications() {
                Ok(store) => (store, false),
                Err(e) => {
                    crate::event_log::log_error(
                        "CRYPTO",
                        format!(
                            "Could not open medication vault (refusing to overwrite vault on disk): {e}"
                        ),
                    );
                    (MedicationStore::default(), true)
                }
            };
        Self {
            logged_in: false,
            busy: false,
            status_message: "Ready".to_string(),
            error_message: String::new(),
            username: String::new(),
            patient_name: String::new(),
            patient_id: String::new(),
            glucose_display: "--".to_string(),
            glucose_mg_dl: 0.0,
            result_unit: unit.clone(),
            trend_arrow: 3,
            trend_symbol: "→".to_string(),
            trend_description: "Stable".to_string(),
            range_status_label: "Waiting".to_string(),
            range_color_hex: "#22c55e".to_string(),
            target_range_display: crate::models::format_target_range(
                crate::models::DEFAULT_TARGET_LOW_MG_DL,
                crate::models::DEFAULT_TARGET_HIGH_MG_DL,
                &unit,
            ),
            target_low_mg_dl: crate::models::DEFAULT_TARGET_LOW_MG_DL,
            target_high_mg_dl: crate::models::DEFAULT_TARGET_HIGH_MG_DL,
            last_updated: "Never".to_string(),
            graph_points_json: "[]".to_string(),
            reading_age_display: String::new(),
            reading_stale: false,
            alerts_snoozed: settings.is_snoozed(now),
            snooze_until_display: crate::session::format_snooze_until(
                settings.snooze_until_epoch,
                now,
            ),
            last_successful_fetch_epoch: None,
            last_history_persist_epoch: 0,
            stats_window: crate::analytics::StatsWindow::from_code(&settings.stats_window)
                .code()
                .to_string(),
            ea1c_headline: "eA1C --% • GMI --% • TIR --%".to_string(),
            ea1c_subline: "Accumulating CGM readings for A1C / GMI prediction...".to_string(),
            ea1c_display: "--%".to_string(),
            gmi_display: "--%".to_string(),
            tir_display: "--%".to_string(),
            accessible_summary: crate::models::accessible_glucose_announcement(
                &GlucoseSnapshot::default(),
                &settings,
                false,
                "",
            ),
            sensor_status_display: "—".to_string(),
            sensor_serial: String::new(),
            sensor_in_warmup: false,
            sensor_expiring_soon: false,
            last_sensor_expiry_alert_epoch: 0,
            snooze_until_epoch: settings.snooze_until_epoch,
            snooze_updated_at_epoch: settings.snooze_updated_at_epoch,
            last_alert: None,
            desktop_active: true,
            alerts_paused_inactive: false,
            desktop_was_suppressed: false,
            post_resume_refresh_grace_until_epoch: 0,
            snapshot: GlucoseSnapshot::default(),
            creds: None,
            glucose_history,
            history_vault_load_failed,
            meds_vault_load_failed,
            active_refresh: None,
            refresh_seq: 0,
            login_in_flight: false,
            session_generation: 0,

            country: crate::api::normalize_country_code(&settings.country),
            language: settings.language.clone(),
            theme_mode: settings.theme_mode.clone(),
            ui_zoom_percent: crate::models::clamp_ui_zoom_percent(settings.ui_text_scale),
            high_contrast_mode: settings.high_contrast_mode,
            window_mode: settings.window_mode.clone(),
            overlay_visible: settings.overlay_visible
                || settings.window_mode == "overlay"
                || settings.window_mode == "overlayTransparent",
            overlay_only_mode: settings.overlay_only_mode,
            overlay_on_all_desktops: settings.overlay_on_all_desktops,
            overlay_dark_theme: settings.overlay_dark_theme,
            overlay_opacity_percent: settings.overlay_opacity_percent.clamp(20, 100),
            overlay_screen_name: settings.overlay_screen_name.clone(),
            overlay_x: settings.overlay_x,
            overlay_y: settings.overlay_y,
            overlay_width: settings.overlay_width.clamp(230, 600),
            overlay_height: settings.overlay_height.clamp(80, 260),
            window_screen_name: settings.window_screen_name.clone(),
            window_x: settings.window_x,
            window_y: settings.window_y,
            window_width: settings.window_width.clamp(780, 3840),
            window_height: settings.window_height.clamp(540, 2160),
            show_glucose_in_tray_icon: settings.show_glucose_in_tray_icon,
            show_glucose_in_tray_tooltip: settings.show_glucose_in_tray_tooltip,
            tray_only_relevant_out_of_range: settings.tray_only_relevant_out_of_range,
            autostart_enabled: settings.autostart_enabled,
            start_minimized: settings.start_minimized,
            poll_interval_seconds: crate::models::clamp_poll_interval(
                settings.poll_interval_seconds,
            ) as i32,
            bring_to_front_enabled: settings.bring_to_front_enabled,
            flash_window_enabled: settings.flash_window_enabled,
            audio_alert_enabled: settings.audio_alert_enabled,
            use_custom_sound: settings.use_custom_sound,
            custom_sound_path: settings.custom_sound_path.clone(),
            override_threshold: settings.override_threshold,
            custom_target_low: settings.custom_target_low,
            custom_target_high: settings.custom_target_high,
            credentials_encrypted: crate::paths::credentials_file_path().exists(),
            remember_password: settings.remember_password,
            credentials_vault_path: crate::paths::credentials_file_path()
                .to_string_lossy()
                .into_owned(),
            data_source: if settings
                .data_source
                .trim()
                .eq_ignore_ascii_case("home_assistant")
            {
                "home_assistant".to_string()
            } else {
                "librelinkup".to_string()
            },
            ha_url: settings.ha_url.clone(),
            ha_sensor_entity_id: settings.ha_sensor_entity_id.clone(),
            ha_discovered_patients_json: "[]".to_string(),
            ha_token_configured: false,
            ha_sync_medications: settings.ha_sync_medications,
            ha_sync_snooze: settings.ha_sync_snooze,
            sensor_expiry_alert_hours: settings.sensor_expiry_alert_hours.clamp(0, 168),
            urgent_low_mg_dl: settings.effective_urgent_low(),
            alert_repeat_minutes: settings.alert_repeat_minutes.clamp(1, 240) as i32,
            stale_after_minutes: settings.effective_stale_after_minutes() as i32,
            alert_on_stale: settings.alert_on_stale,
            pause_alerts_when_desktop_inactive: settings.pause_alerts_when_desktop_inactive,
            desktop_idle_minutes: settings.effective_desktop_idle_minutes() as i32,
            check_updates_on_startup: settings.check_updates_on_startup,
            update_available: false,
            latest_version: format!("v{}", env!("CARGO_PKG_VERSION")),
            update_url: crate::updater::GITHUB_RELEASES_PAGE_URL.to_string(),
            update_download_url: crate::updater::GITHUB_RELEASES_PAGE_URL.to_string(),
            update_status_message: format!("Current version: v{}", env!("CARGO_PKG_VERSION")),
            checking_for_updates: false,
            installing_update: false,
            last_notified_update_version: String::new(),
            last_update_check_epoch: 0,
            event_log_json: "[]".to_string(),
            event_log_count: 0,

            medication_store,
            medication_last_notified: HashMap::new(),
            medications_json: "[]".to_string(),
            medication_doses_json: "[]".to_string(),
            graph_doses_json: "[]".to_string(),
            medications_summary: "No medications configured".to_string(),
            medications_count: 0,
            medication_doses_count: 0,

            app_version: env!("CARGO_PKG_VERSION").to_string(),
            base_settings: settings,
            last_event_log_seq: 0,
            last_graph_markers_key: String::new(),
        }
    }
}

thread_local! {
    static STATE: RefCell<AppState> = RefCell::new(AppState::default());
}

type TelemetryQtThread =
    cxx_qt::CxxQtThread<crate::bridge::qobject_bridge::qobject::TelemetryController>;

static TELEMETRY_QT_THREAD: OnceLock<Mutex<Option<TelemetryQtThread>>> = OnceLock::new();
static DIRTY_TICK_QUEUED: AtomicBool = AtomicBool::new(false);

/// Registers the active `TelemetryController` Qt thread handle so state mutations across
/// controllers and async tasks can trigger an event-driven refresh without QML polling.
pub fn register_telemetry_qt_thread(qt_thread: TelemetryQtThread) {
    let slot = TELEMETRY_QT_THREAD.get_or_init(|| Mutex::new(None));
    *slot.lock().unwrap_or_else(|e| e.into_inner()) = Some(qt_thread);
    DIRTY_TICK_QUEUED.store(false, Ordering::Release);
}

/// Coalesces cross-controller and background state changes into a single queued
/// `TelemetryController::tick()` invocation on the Qt GUI thread.
pub fn mark_state_dirty() {
    let Some(slot) = TELEMETRY_QT_THREAD.get() else {
        return;
    };
    let qt_thread = {
        let guard = slot.lock().unwrap_or_else(|e| e.into_inner());
        guard.as_ref().cloned()
    };
    let Some(qt_thread) = qt_thread else {
        return;
    };
    if !DIRTY_TICK_QUEUED.swap(true, Ordering::AcqRel)
        && qt_thread
            .queue(|qobject| {
                DIRTY_TICK_QUEUED.store(false, Ordering::Release);
                qobject.tick();
            })
            .is_err()
    {
        DIRTY_TICK_QUEUED.store(false, Ordering::Release);
    }
}

/// Runs `f` against the shared state. **Qt GUI thread only** - see the module docs.
pub fn with_state<R>(f: impl FnOnce(&mut AppState) -> R) -> R {
    STATE.with(|cell| f(&mut cell.borrow_mut()))
}

/// Replaces the shared state (used by tests that need a clean slate).
pub fn reset_state() {
    DIRTY_TICK_QUEUED.store(false, Ordering::Release);
    STATE.with(|cell| *cell.borrow_mut() = AppState::default());
}

/// Cheap monotonic-ish epoch seconds (UTC).
pub fn now_epoch() -> i64 {
    chrono::Utc::now().timestamp()
}
