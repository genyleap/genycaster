-- Optional device-scoped notification previews. Details are encrypted at rest.
BEGIN;
ALTER TABLE notification_subscriptions ADD COLUMN preview_digest char(64)
    CHECK(preview_digest IS NULL OR preview_digest ~ '^[0-9a-f]{64}$');
ALTER TABLE notification_subscriptions ADD COLUMN preview_granted_at timestamptz;
ALTER TABLE notification_subscriptions ADD CONSTRAINT notification_preview_grant_pair
    CHECK ((preview_digest IS NULL) = (preview_granted_at IS NULL));
CREATE UNIQUE INDEX notification_preview_digest_idx ON notification_subscriptions(preview_digest)
    WHERE preview_digest IS NOT NULL;
ALTER TABLE notification_events ADD COLUMN preview_encrypted text
    CHECK(preview_encrypted IS NULL OR length(preview_encrypted) BETWEEN 32 AND 4096);
INSERT INTO schema_migrations(version) VALUES(23);
COMMIT;
