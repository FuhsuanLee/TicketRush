# Security

Every frame uses CRC32 to detect accidental corruption across its serialized header and payload. The receiver zeroes the CRC field for calculation and rejects mismatches before dispatching business logic. Input payload sizes, operation lengths, IDs, quantities, and concert IDs are validated before use; the fixed protocol maximum bounds allocation and parsing.

CRC32 is an integrity check, not authentication or encryption. This demonstration has no credentials, TLS, or protection against an active attacker. Do not expose it to an untrusted network.

Header and payload are covered together so that errors in routing fields and ticket quantities are detected before inventory changes. The fixed maximum length bounds the storage needed to read a frame. Run `./bin/test_protocol` to show the known CRC32 vector and rejection of a deliberately modified payload. Save the actual terminal output as a screenshot for submission.
