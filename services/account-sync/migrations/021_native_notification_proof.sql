-- Extend possession challenges to native system transports.
BEGIN;
ALTER TABLE notification_endpoint_proofs DROP CONSTRAINT notification_endpoint_proofs_transport_check;
ALTER TABLE notification_endpoint_proofs ADD CONSTRAINT notification_endpoint_proofs_transport_check
    CHECK(transport IN ('fcm','webpush','apns','wns'));
INSERT INTO schema_migrations(version) VALUES(21);
COMMIT;
