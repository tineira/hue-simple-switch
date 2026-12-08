#pragma once

// Sealed format v1 vectors, generated once with Node WebCrypto (X25519, HKDF-SHA256, AES-256-GCM),
// the way the console's browser seals; the script is in the PR that added this file (TIN-1529).
// Written by a script from its JSON output: do not retype.

static const char kVecSkHex[] = "11181f262d343b424950575e656c737a81888f969da4abb2b9c0c7ced5dce3ea";
static const char kVecPkHex[] = "e52b940ad182cfed595624daaaa892f68f14d52c49ae9016b6ab870e080e8300";
static const char kVecPkB64u[] = "5SuUCtGCz-1ZViTaqqiS9o8U1SxJrpAWtquHDggOgwA";
static const char kVecMac[] = "aabbccddeeff";

struct SealVec {
  const char *name;
  const char *role;
  const char *ssid;
  const char *password;  // nullptr: must fail to open
  const char *sealed;
};

static const SealVec kVecs[] = {
    {"casa", "primary", "Casa", "hunter22",
     "Aeeg7RrUiKX_iEwnPCoXs9LO4xlfIjCDJvOEX3CoW1orkJeepayzusHIz9bdaySwQiSBjQvNZXjlJjrYA2-bNayqnZK8ynceQ4mnIBKX6zdITKYzvrJq1ohZJuBPVPTKqId9bzHuDMaFjQT7phDXMmVncaJ1yGpjQC19CQlM"},
    {"iphone", "backup", "Tomas\xe2""\x80""\x99""s iPhone", "s3cret!pw",
     "AR6hmQ0pVd8QLA-4ekN4uAN9GnzBIgBTWw9YgJ_wUYRlkZifpq20u8LJ0Nfedi9VYrIXfllwjid51CnAGXpHvFo09cbH3CeUkEeluz4q7C8GAUZqt03su52oIV9-nrvHCw4c83hochwW01zfUZq4b0ZerhW_fm39Jyw3fIDV"},
    {"long64", "secondary", "Piso2", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
     "AfZ2sIAc1Lr-qA9xhUtDqRNa2mW5daEyQdSUnZYu2H57kpmgp661vMPK0djfCC5SHoxzumCjqrsjo_8PHkNRzPh7VDyUhNgYRc6xKV6sn5OheQNadUTJo8cckJ6UyKjbRuNfioiRzDKSAJcMn-AIz5dZdN10SDG4Y93a1pZN"},
    {"empty", "primary", "Open", "",
     "AVkTlPIRQvJAYqgvu8cDfdHuy5e38PQ-RmkbWmPcAiZRk5qhqK-2vcTL0tngpxDAGjQOZf0-vhbOTyca6HrjY-sc_AwtGav0Hui_kOWiJP6nneINR75MaL9LL3rzHwV4Aszb6lpAO0UnpGywCLWQhjGmzxaTh_dkrJEri4vb"},
    {"bad_len", "primary", "Casa", nullptr,
     "AYVo4BiWRnTGdKDE4dDdGudhVgroRCwj1WIMkAof3PFFlJuiqbC3vsXM09rhBr21C_iAP2j3aGtsHZk8apd62ZfzGyCF3U0HVOXkLSr0Pg91GliGCDuiZNMqiB6YVEobkMNMxhZPy03aoGX72-TwuYfrdH2gcTcIoWUYSyrP"},
    {"bad_pad", "primary", "Casa", nullptr,
     "AUcnveZQux3eMT-7JZIx-RQmY9BLnM7qdwntFRoOzn4MlZyjqrG4v8bN1NviD7ZANz7_RE_ZnkgMtUfxFuDRg0TnoWW9jVUXWzRj_9e7poRaGPFzmfHUGOHt02-gINYVVFfmBafSJ2gmCh7cBjLymQKmOR_ID5WpTWBXLH9N"},
};

// The fixed vector in the console's docs/device-api.md ("Test vector"), read from its table by
// the same script: the browser and both firmwares test these exact bytes.
static const char kDocSkHex[] = "436c3f8ceecc416efefbbc15c07e2039831334ff4de955aecec2aab35fbef152";
static const char kDocPkB64u[] = "lOA59w7_o7azx_RmYCZMbnZFfvrhYtovmzI0u4XEaXM";
static const char kDocMac[] = "aabbccddeeff";
static const char kDocRole[] = "backup";
static const char kDocSsid[] = "Tomas\xe2""\x80""\x99""s iPhone";
static const char kDocPassword[] = "hunter22";
static const char kDocSealed[] =
    "ASFlq33Pf7r833i1MuhA2tGKmpKXeflNFFMQlbZs0UEUAAECAwQFBgcICQoLEHqmNL3wkL0Q6YYFkpcnHaP02EeG6jcV8p57W3jHPTR4fD5vKIqkbIgCZgrmN-wXMM_fAZCZ5sRo1toDj3SRx2wW5FLlmTDZoMsoqFAN7LFE";
