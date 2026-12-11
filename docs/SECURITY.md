# Security

Every frame uses CRC32 to detect accidental corruption across its serialized header and payload. The receiver zeroes the CRC field for calculation and rejects mismatches before dispatching business logic. Input payload sizes, operation lengths, IDs, quantities, and concert IDs are validated before use; the fixed protocol maximum bounds allocation and parsing.

CRC32 is an integrity check, not authentication or encryption. This demonstration has no credentials, TLS, or protection against an active attacker. Do not expose it to an untrusted network.
