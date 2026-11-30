-- Per-device source routing. Never equate identities across networks.
BEGIN;
ALTER TABLE notification_subscriptions ADD COLUMN source_mode text NOT NULL DEFAULT 'all'
    CHECK(source_mode IN ('all','farcaster','hypersnap'));
ALTER TABLE notification_subscriptions ADD COLUMN source_changed_at timestamptz NOT NULL DEFAULT now();
ALTER TABLE notification_deliveries ADD COLUMN source_provider text
    CHECK(source_provider IN ('farcaster','hypersnap'));
INSERT INTO schema_migrations(version) VALUES(22);
COMMIT;
