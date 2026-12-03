# 111. Modules carry signed provenance: who vouches for them, which measured compiler built them, and who rebuilt them

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-03)

## Context

Dean (2026-12-03): "I need a way to bundle a compiler's HMAC and use a key to sign the interfaces and proofs so that another compiler can check whether it was built with an untampered compiler. More like cryptographic signatures so that we can trust or not trust the compiler that built a module."

Today a module's trust rests on claims nobody signs:

- The certificate ([ADR 0024](0024-published-proof-certificates.md)) lists the interfaces a module provides and requires and its trusted items. Format 3 ([ADR 0073](0073-prover-identity-abi-version-and-advisories.md)) adds `prover`, `solver` and `engines`, which advisories match. ADR 0073 says plainly that this "does nothing against a malicious producer, who can write any `prover` line".
- [ADR 0079](0079-pia-module-format.md) (Proposed) gives Pia IR frames a CRC and a hash chain, and the certificate a module hash, an artifact hash and a proof table hash. It leaves signing to "ADR 0024's concern".
- [abi.md](../abi.md) puts integrity on the platform code signature. That says who shipped an image, not which compiler built it, and a `.piai` or a Pia IR file has no code signature at all.

The request bundles two things that have to be separated. "A compiler's HMAC" checked by "another compiler" cannot work: an HMAC's checker holds the maker's key, and a key inside piac is a key inside every copy of piac. The same is true of any secret embedded in a binary we hand out, so a compiler cannot vouch for itself. What can work is a public **measurement** of the compiler (a hash of its bytes) plus **signatures by keys that live outside the compiler** on statements that name that measurement.

Dean's follow-up (2026-12-03): "We can use the SHA256 of the compiler and have that hash embedded as a symbol. That can then be used as key material, a seed, when signing an interface. This way the compiler binary itself is the attesting tool, and tamper-proof mechanisms should be employed if we can for this purpose." Section 2 keeps that intent and says why the seed itself has to move out of the binary.

**The goal** (Dean, 2026-12-03, open on the mechanism): "we need this to be able to ship trustworthy pre builds of the library, and have future compilers explicitly check whether a modules proof certificate has been tampered with." So the design is judged by two tests:

- **G1. Trustworthy prebuilt libraries.** The Pia project (and anyone else) can ship prebuilt `lib/Pia` modules, and a user can tell they were built from the published source by a genuine piac release.
- **G2. Tamper checks in every future compiler.** A piac importing a prebuilt module refuses it, before parsing it, if its certificate, interfaces, Pia IR or object differ from what was signed, and says which.

The full design, with the statement formats, key custody, the policy file and prior art, is in [docs/provenance.md](../provenance.md).

## Decision

### 1. Signatures, not HMACs, for anything checked by someone else

Ed25519 (RFC 8032) signatures over Pia-owned canonical statements. HMAC-SHA-256 is kept for the one place where maker and checker are the same party: an organisation's shared proof cache and build cache, so piac refuses cache entries written without that organisation's key. That is a later step and does not answer the provenance question.

### 2. Compilers are measured and their releases are signed

A measurement is the SHA-256 of a released file as shipped. Each piac release has a **release statement**: version, commit, source and lockfile hashes, host toolchain, target, the measurement of each shipped binary, Z3, ABI and IR versions, and how many independent builders reproduced the binaries. It is signed by the release key for that minor series, and checked into `security/releases/` so the repository history is a public log of every release the project signed.

**The compiler's hash is an identity claim, not key material.** Deriving the signing key from the compiler's SHA-256, as proposed, would make the key public: the hash of a released binary is what every user computes to check a download, so anyone could derive the key and sign without running piac, and a tampered piac could carry the genuine hash as a constant. Obfuscation cannot protect a value that is public to begin with. So the design keeps each part of the idea where it holds (provenance.md, "The compiler as its own attesting tool"):

- The hash goes **inside** every signed statement (`compiler` and `file` lines), where anyone can recompute and compare it.
- **piac self-checks at start**: it measures its own executable, writes that measurement (never a constant), looks it up in the signed release statements, reports a binary that is not a released piac, and refuses to sign for one. This is integrity, not security; the verifier checks the release signature itself.
- Where hardware can make "only this binary can use this key" true, an **attested builder** runs piac in a TEE with remote attestation (Nitro Enclaves, SEV-SNP, TDX): the enclave's key is bound by the CPU's report to the measurement of the code inside. That is the proposal with the seed moved into hardware. It is an optional signer role a policy can require, not the baseline, since laptops and Apple silicon cannot do it.

### 3. Each module build has a signed statement

A **module statement** names the module, the hashes of its certificate, interfaces, Pia IR and object sections, the measurement of the piac that built it and the release statement that names that measurement, its source tree hash, the statements of the modules it imports, and the builder. No timestamps or paths, so a reproducible build gives a byte-equal statement. Signatures are over the statement framed by its kind (DSSE's pre-authentication encoding), held in `__PIA_SIG,__sig` / `.pia_sig` for objects and a detached `.piasig` next to `.piai` and Pia IR files. Several parties (producer, builder, rebuilders) sign the same statement independently.

piac computes statements and never holds a private key. `pia-cert sign` or a Bazel action signs, so signing can happen on a separate machine.

### 4. Keys

An offline **Pia root** key (Ed25519 on two hardware tokens held by Dean) certifies one **release key per minor series**, bounded to that series, held by CI in a protected environment that only the tagged release workflow can use. The root's public key is compiled into piac, pia-cert and the runtime. **Producers** and **rebuilders** use their own keys (a key file, PKCS#11 or the macOS keychain). Nothing is fetched over the network.

**Libraries that release on their own.** Dean may later split the libraries into repositories that release independently (2026-12-03). The design does not assume one monorepo release:

- The root also certifies **library keys**: one per library repository, held by that repository's release workflow, each **scoped to a module prefix** (`Pia.Http.*`) and listing which module names it may sign. A key certified for `Pia.Http.*` cannot vouch for `Pia.Mem.*`, and the default policy trusts root-certified library keys within their scope, so users configure nothing per library. Third-party organisations use their own producer keys, trusted by policy.
- **Version skew is expected.** A library's module statement names the piac that built it and carries that piac's release statement and the release key's certificate in its envelope, so any piac can check it, older or newer, without a shared release. The importer accepts it when the ABI and Pia IR versions match its own (ADR 0073, ADR 0079), the building piac's release is signed and not revoked, and its policy's `[compiler]` rules hold. A mismatched ABI or IR version is refused with the version that built it, so the fix (rebuild with a compatible piac, or upgrade) is named.
- Each library repository keeps its own `security/releases/` log of what it signed; revocations of library keys are signed by the root and published in this repository's `security/revocations/`.

How to split the libraries is not designed here.

### 5. Verification policy: trusted prebuilds are used, untrusted ones are reproved

piac, `pia-cert check`, the link step and (later) the launch check read a **trust policy**, `pia-trust.toml`: which signers may vouch for which module prefixes, whether the compiler must be a released, reproduced piac, and how many rebuilder signatures each module needs. Envelopes and hashes are checked before any covered bytes are parsed.

**Untrusted prebuilds are rebuilt and reproved, not refused** (Dean, 2026-12-03: "because the modules can ship the bytecode too, an untrusted proof or prebuild just means the compiler can rebuild and reprove with a warning"). A module ships its Pia IR and proof obligations ([ADR 0079](0079-pia-module-format.md)), so an importer never has to take a stranger's word for a proof: it can redo it.

- **Trusted** (built in the same build; shipped with piac and covered by its release statement; signed by a root-certified library key within its prefix; or signed by a policy signer, built by a trusted piac release and not revoked): used as shipped, with no reproof.
- **Untrusted** (unsigned, an unknown key, a piac no trusted release names, a revoked key or compiler, or hashes that do not match the signature): piac discards the shipped proof table and object, **reproves every goal from the shipped Pia IR with its own verifier, and generates code from that IR itself**, then warns: `warning: Acme.Codec is not signed by a trusted key; reproved 412 goals from its Pia IR and rebuilt it (3.1 s) [reproved_prebuild]`. The result is exactly as sound as a module built from source by the importing piac. The reproved module is cached under its module hash, so the cost is paid once.
- **Soundness never rests on a signature.** A signature saves the reproof and rebuild time and records provenance, and it is the only check available for code the importer does not rebuild (below). It never makes an unproved goal count as proved.
- **Trusted items are not reproved**, because they are not proofs: a module's `extern` contracts, `@assume`s, lowerings and `--allow-unproved` goals stay trusted items in `--trust-report`, signed or not.
- `[reprove] mode` in the policy is `untrusted` (the default), `always` (reprove even signed modules, for audits and CI), or `never` (refuse what is untrusted instead of reproving it, for deployments that must not spend proof time at build).

**When reproving is not possible**, the strongest default is to refuse, naming the module and the reason, and `--trust-unsigned=<Module>` is the explicit, narrow way past it. It accepts that module's shipped certificate and object as they are, and makes the module a trusted item in `--trust-report` (as `--accept-advisory` does). It is needed only when:

- **No Pia IR was shipped**: only an object and a `.piai`. There is nothing to reprove from.
- **A goal fails or runs out of rlimit** under the importer's piac (a different piac, Z3 or rlimit can disagree with the producer's). The error lists the goals; raising `--rlimit` and trying again is the first remedy.
- **A Lean-proved item** needs the Lean toolchain and Mathlib its receipt names, and the importer does not have them.
- **The machine code is loaded, not rebuilt**: a shared library that the program loads at run time is the producer's code, whatever the importer reproved. The importer can link its own rebuild instead; if it loads the shipped library, only a signature or `--trust-unsigned` vouches for it.

**Prebuilds ship their Pia IR** (Dean, 2026-12-03: the fallback "only works if we have the bytecode too"). So:

- Every module the Pia project signs (piac's release and every root-certified library key) **must** ship its Pia IR and proof obligations. The release workflow refuses to sign a module statement without an `ir` line, so anyone can audit a signed release with `[reprove] mode = "always"`, and a revoked key or compiler never strands a library.
- `pia_library` and `piac --emit=ir` write the IR by default for anything published; third parties are encouraged but not required to ship it.
- An **untrusted module with no IR is refused**, naming the module and that it shipped no IR. The only way past is `--trust-unsigned=<Module>`, which shows in `--trust-report`.

### 6. Revocation

- Compilers: ADR 0073 advisories, extended with `measurement = [...]` to revoke a specific binary.
- Keys: `pia-revoke` statements in `security/revocations/`, signed by the certifying key (the root, for release keys) or the key itself, compiled into the tools and extendable with `--advisories=<dir>`. A revoked key's signatures all stop counting, since without a trusted timestamp a backdated signature cannot be told apart. A module or release that another key also signed still passes on that signature.
- Release keys are bounded to their series: a 0.2 key's signature on a 0.3 release statement is refused. Library keys are bounded to their module prefix.

### 7. Reproducible builds, and diverse builds of piac

- CI builds every `tests/verify` module twice in different directories and compares objects, certificates and Pia IR byte for byte.
- A release is signed only after two builders on different infrastructure (GitHub runners and BuildBuddy executors) produce the same piac measurements.
- A **diverse output check** builds piac with two unrelated host clangs and requires bit-identical outputs on the `tests/verify` corpus. No GCC, since nothing may depend on GPL software.

### 8. Stated limits

The signatures say which compiler built a module and who vouches for it. They do not defeat Thompson's trusting-trust attack when every builder uses the same subverted host compiler; the diverse output check narrows that, and true diverse double-compiling becomes possible with the self-hosted front end (1.0). Codegen stays trusted: nothing checks that machine code implements the verified IR. The trust report says both.

### 9. Cryptography is proved code

HACL\* (`hacl-packages`, Apache 2.0 or MIT; generated from F\* proofs of correctness, memory safety and constant time) for Ed25519, SHA-2 and HMAC. Later, `Pia.Crypto`, proved in Pia and tested against HACL\* and the RFC vectors, replaces it in the runtime check.

Decided (Dean, 2026-12-03): HACL\* goes in the compiler and its tools (piac, pia-cert, the runtime check). It is not BoringSSL, which stays a library dependency only where it is needed (networking and TLS) and only on platforms that support it.

## Options considered

| | Signed statements with measured compilers (chosen) | Key seeded from piac's hash, or an HMAC key in piac | Platform code signing only | Sigstore keyless signing |
| --- | --- | --- | --- | --- |
| **G1**: trustworthy prebuilt libraries | Yes: release-signed, reproduced, rebuildable | No: anyone can produce a "trusted" prebuild | Partly: says who shipped it, not from what source or compiler | Yes, for whoever ran the workflow |
| **G2**: a future piac detects a tampered certificate | Yes, before parsing, naming the part that changed | No: a tamperer re-signs with the public seed | Only for Mach-O images, not `.piai` or Pia IR, and piac does not check it | Yes, with a network or a bundled trust root |
| Checkable by a third party | Yes | No: the seed is public, so anyone can forge | Yes | Yes |
| Says which compiler built the module | Yes, by measurement and a signed release | Claims to, but forgeable | No | Only as an unchecked claim in the attestation |
| Covers `.piai` and Pia IR files | Yes, detached `.piasig` | Yes | No | Yes |
| Offline, reproducible checks | Yes | Yes | Yes | Needs a TUF trust root and log inclusion proofs |
| New dependencies | HACL\* | None | None | JSON, X.509, the Sigstore trust root |

Attested builders (section 2) are not an alternative to the chosen design but a stronger signer within it.

Sigstore is a sound choice for the project's own release artifacts and can be added beside the release statement (GitHub artifact attestations), but piac's checks should not depend on it.

## Consequences

- An importer never relies on a stranger's proof: an untrusted prebuilt module is reproved and rebuilt from its Pia IR, with a warning naming why it was untrusted.
- Signing is an optimisation and a provenance record for whole-IR modules, and a requirement only for shipped machine code the importer loads without rebuilding. Producers who ship Pia IR need not sign for their users to be safe.
- Reproving depends on ADR 0079: Pia IR, its proof obligations and reading them back (its steps 1, 3 and 6). Until those land, an untrusted prebuild can only be refused or admitted with `--trust-unsigned`.
- Reproducibility becomes a tested property of piac and of every module, not a hope. Changes that add a path or a timestamp to output fail CI.
- The project takes on key custody: an offline root, a release key per series, and the release workflow's protected environment.
- Certificate format 5 adds a `statement` line (the hash the signatures cover), so `pia-cert dump` shows it and the link check can tie certificate and signature together. The interface hash does not change, so signing never changes a witness symbol.
- A new trusted dependency, HACL\*, until `Pia.Crypto` replaces it.

## Release

This changes what piac and pia-cert accept, so it goes to a minor release, never a patch. Decided (Dean, 2026-12-03): steps 1 to 4 in **0.2.0**, steps 5 to 9 in **0.3.0**.

## Steps

1. **Reproducible modules.** Objects without paths or timestamps; the twice-built comparison over `tests/verify` in CI.
2. **Statements and envelopes.** HACL\* as a Bazel module; the module statement, the envelope, `__PIA_SIG,__sig` / `.pia_sig` / `.piasig`; `pia-cert sign`, `pia-cert verify`, `pia-cert dump` showing signatures; certificate format 5's `statement` line. Skills: `piac-build`. Docs: this page and abi.md's trust model.
3. **Releases.** The Pia root and the 0.2 release key; the release statement; `security/releases/`; two-builder reproduction in the release workflow, which refuses to sign otherwise.
4. **Policy.** `pia-trust.toml`, `--trust-policy`, `--trust-unsigned`, reproving untrusted prebuilds from Pia IR with the `reproved_prebuild` warning and `[reprove] mode` (needs ADR 0079's reader), checks in piac's import path, `pia-cert check` and the Bazel rules; signers and compilers in `--trust-report`.
5. **Revocation.** `pia-revoke`, `security/revocations/`, advisories by measurement.
6. **Rebuilders.** Rebuilder signatures and the quorum; a `pia-cert rebuild` that rebuilds a module from its statement and signs if the bytes match.
7. **Diverse output check** for piac in a nightly job.
8. **Launch check** in the runtime, when abi.md's Layer 2 lands; **cache MACs**; then `Pia.Crypto`.
9. **Attested builders**: a CI builder in a Nitro Enclave or SEV-SNP guest, its attestation report beside its signature, and `builder attested` in the policy.

The self-check of section 2 is part of step 3.

## Questions for Dean

1. **The compiler as attesting tool.** Decided (Dean, 2026-12-03): the compiler's hash is a signed identity claim, keys stay outside the binary, piac self-checks at start, and attested builders come later (step 9).
2. **Release key custody.** Decided (Dean, 2026-12-03): our own offline Ed25519 root on two hardware tokens, certifying a release key per minor series. Sigstore may be added for the release tarballs, but piac's checks do not depend on it.
3. **Default for unsigned prebuilt modules.** Decided (Dean, 2026-12-03), first as "refuse unless named with `--trust-unsigned`", then revised the same day: since modules ship their Pia IR, an untrusted prebuild is rebuilt and reproved from it with a warning. Refusal, and `--trust-unsigned`, remain only for modules that cannot be reproved (section 5).
4. **Release split.** Decided (Dean, 2026-12-03): steps 1 to 4 in 0.2.0, steps 5 to 9 in 0.3.0.
