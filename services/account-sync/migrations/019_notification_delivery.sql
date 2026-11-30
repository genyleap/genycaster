-- Session-scoped notification delivery; no protocol signing credentials.
BEGIN;
CREATE TABLE IF NOT EXISTS notification_subscriptions (
    id uuid PRIMARY KEY,
    issuer text NOT NULL,
    subject text NOT NULL CHECK (subject ~ '^(farcaster|hypersnap):[1-9][0-9]{0,19}$'),
    session_hash char(64) NOT NULL REFERENCES account_sessions(token_hash) ON DELETE CASCADE,
    transport text NOT NULL CHECK (transport IN ('fcm','apns','wns','webpush','linux-session')),
    endpoint_digest char(64) NOT NULL UNIQUE CHECK (endpoint_digest ~ '^[0-9a-f]{64}$'),
    endpoint_encrypted text NOT NULL CHECK (length(endpoint_encrypted) BETWEEN 32 AND 8192),
    kinds text[] NOT NULL CHECK (cardinality(kinds) BETWEEN 1 AND 7
      AND kinds <@ ARRAY['reply','mention','reaction','recast','follow','quote','buzz']::text[]),
    created_at timestamptz NOT NULL DEFAULT now(),
    UNIQUE(session_hash,transport),
    UNIQUE(id,issuer,subject)
);
CREATE INDEX IF NOT EXISTS notification_subscriptions_owner_idx ON notification_subscriptions(issuer,subject);
CREATE TABLE IF NOT EXISTS notification_source_cursors (
    issuer text NOT NULL, subject text NOT NULL, source text NOT NULL,
    cursor text NOT NULL CHECK(length(cursor) <= 4096),
    updated_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY(issuer,subject,source)
);
CREATE TABLE IF NOT EXISTS notification_events (
    issuer text NOT NULL, subject text NOT NULL,
    event_id text NOT NULL CHECK(length(event_id) BETWEEN 1 AND 192),
    kind text NOT NULL CHECK(kind IN ('reply','mention','reaction','recast','follow','quote','buzz')),
    occurred_at timestamptz NOT NULL,
    target_kind text NOT NULL CHECK(target_kind IN ('inbox','cast','profile')),
    target_id text NOT NULL CHECK(length(target_id) <= 64),
    created_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY(issuer,subject,event_id)
);
CREATE TABLE IF NOT EXISTS notification_deliveries (
    subscription_id uuid NOT NULL, issuer text NOT NULL, subject text NOT NULL, event_id text NOT NULL,
    attempts integer NOT NULL DEFAULT 0 CHECK(attempts BETWEEN 0 AND 8),
    next_attempt_at timestamptz NOT NULL DEFAULT now(),
    lease_id uuid, lease_until timestamptz, delivered_at timestamptz, terminal_at timestamptz,
    PRIMARY KEY(subscription_id,event_id),
    FOREIGN KEY(subscription_id,issuer,subject) REFERENCES notification_subscriptions(id,issuer,subject) ON DELETE CASCADE,
    FOREIGN KEY(issuer,subject,event_id) REFERENCES notification_events(issuer,subject,event_id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS notification_deliveries_pending_idx ON notification_deliveries(next_attempt_at)
    WHERE delivered_at IS NULL AND terminal_at IS NULL;
GRANT SELECT,INSERT,UPDATE,DELETE ON notification_subscriptions,notification_source_cursors,
    notification_events,notification_deliveries TO genycaster_api;
INSERT INTO schema_migrations(version) VALUES(19) ON CONFLICT DO NOTHING;
COMMIT;
