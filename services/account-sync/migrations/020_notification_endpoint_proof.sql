-- A pending endpoint proof is not an active subscription.
BEGIN;
-- Stage 3 enrollment had no proof of endpoint possession. Require fresh opt-in.
DELETE FROM notification_subscriptions;
CREATE TABLE notification_endpoint_proofs (
    id uuid PRIMARY KEY,
    issuer text NOT NULL,
    subject text NOT NULL,
    device_key text NOT NULL,
    session_hash char(64) NOT NULL REFERENCES account_sessions(token_hash) ON DELETE CASCADE,
    transport text NOT NULL CHECK(transport IN ('fcm','webpush')),
    endpoint_digest char(64) NOT NULL UNIQUE,
    request_digest char(64) NOT NULL,
    proof_digest char(64) NOT NULL,
    expires_at timestamptz NOT NULL,
    UNIQUE(issuer,subject,device_key,transport)
);
CREATE INDEX notification_endpoint_proofs_expiry ON notification_endpoint_proofs(expires_at);
GRANT SELECT,INSERT,DELETE ON notification_endpoint_proofs TO genycaster_api;
INSERT INTO schema_migrations(version) VALUES(20);
COMMIT;
