-- B2-0：家から見る用の利用者（fairarena_view）に見せる物。postgres で fairarena に流す（何度流しても同じ）。
-- パスワードの指紋・TOTP の秘密の値・Cookie とトークンの指紋の列は見せない。
-- 表を足したら、ここにも足す（cutover.sh と、ランクサーバーを起こし直した後の remote_deploy.sh が流す）。
GRANT SELECT (id, name, totp_last_step, created_at, disabled_at) ON admins TO fairarena_view;
GRANT SELECT (id, name, fingerprint, created_at, revoked_at) ON admin_devices TO fairarena_view;
GRANT SELECT (admin_id, device_id, created_at, expires_at, last_used_at) ON admin_sessions TO fairarena_view;
GRANT SELECT (id, name, admin_id, created_at, expires_at, revoked_at) ON admin_tokens TO fairarena_view;
GRANT SELECT ON admin_logins, admin_login_failures, metrics, events, lobby_waits, matches, match_players,
    match_atd_pairs, conn_events, detections, match_traffic, schema_version TO fairarena_view;
    