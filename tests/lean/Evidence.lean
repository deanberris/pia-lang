/-
When can piac take a cached or prebuilt result as a proof, and when can an
attacker who writes those results make it accept a goal that does not hold?

piac skips solving a goal when it is handed evidence that the goal was
proved: a proof cache entry (`proved <cost>`, ADR 0032), a verdict file
from `pia-solve` (ADR 0115), a Lean receipt (ADR 0061), or a prebuilt
module's certificate (ADR 0024, ADR 0111). This file asks what such
evidence must be for it to be safe against an attacker who can write any
file piac reads, and copy any evidence an honest prover wrote. It ignores
how the files got there (a cache, a download, a build system): the
attacker is assumed to control all of them.

The model is symbolic. A goal has a validity that piac cannot see without
proving it. Evidence is a value; piac's check is a predicate on the goal it
is building and the evidence. The attacker can write the evidence it can
make on its own (`forge`) and any evidence an honest prover issued
(`issued`), for any goal. Hashes are injective and a secret key's tags
cannot be made without the key: those are assumptions, the standard
symbolic ones, and the theorems say exactly where each is used.

Results:

1. `safe_iff`: piac is safe exactly when what honest provers issued and
   what the attacker can make are each accepted only for valid goals.
2. `keyless_safe_iff`: if every accepted evidence has a twin the attacker
   can make (the check uses no secret), piac is safe exactly when its
   check is a proof checker, that is, accepting implies the goal holds.
   No keyless scheme that does not check the proof is safe.
3. `plain_unsafe`: verdicts that name the goal's hash, the solver's
   signature and `proved`, which is what the proof cache, ADR 0115's
   verdict files and Lean receipts are today, are keyless, so one invalid
   goal makes piac unsafe. The solver signature is a public hash and adds
   nothing against an attacker.
4. `tagged_safe`: verdicts tagged with a key that only honest provers hold
   are safe, given four conditions, and `collision_unsafe`,
   `unsound_prover_unsafe`, `leaked_key_unsafe` and `manifest_unsafe` show
   each condition is necessary: dropping it admits an attack.
5. `checked_safe`: a certificate checked by a sound checker is safe against
   every attacker, with no key at all. Solving the goal again is such a
   check, and the only keyless one available today.

So the necessary and sufficient conditions are:

* (C1) piac checks evidence against the goal it computed itself from the
  source, never against a goal named by the evidence or a manifest beside
  it (`manifest_unsafe`);
* (C2) the evidence binds the whole goal, by a collision-free hash of the
  full query (`collision_unsafe`);
* (C3) the evidence was issued only after a sound prover proved that goal
  (`unsound_prover_unsafe`), which is what solver signatures and
  advisories maintain;
* (C4) the attacker cannot make accepted evidence on its own: either the
  check is itself a proof check (`checked_safe`), or accepted evidence
  carries a tag that only honest provers can make (`tagged_safe`,
  `leaked_key_unsafe`, `keyless_safe_iff`).

What is assumed, not proved: that SHA-256 has no collisions we will meet,
that tags cannot be forged without the key (Ed25519, HMAC-SHA-256), that
Z3, the Presburger stage and Lean's kernel are sound, and that the piac
doing the checking is itself genuine (ADR 0111's self-check and signed
releases). Each is a named hypothesis below, and the necessity theorems
show none can be left out.
-/

namespace Pia.Evidence

/-! ## The general setting -/

/-- What piac checks, and what the attacker can write. `G` is a goal as
piac computes it from the source, `E` is evidence. -/
structure Setting (G E : Type) where
  /-- Whether the goal holds. piac cannot see this without a proof. -/
  Valid : G → Prop
  /-- piac takes `e` as a proof of `g`. -/
  accept : G → E → Prop
  /-- Evidence an honest prover wrote. The attacker can copy it and
  offer it for any goal. -/
  issued : E → Prop
  /-- Evidence the attacker can make on its own. -/
  forge : E → Prop

variable {G E : Type}

/-- Everything the attacker can put in front of piac. -/
def Setting.Reach (S : Setting G E) (e : E) : Prop := S.issued e ∨ S.forge e

/-- No poisoning: whatever the attacker offers, piac accepts it only for a
goal that holds. -/
def Setting.Safe (S : Setting G E) : Prop :=
  ∀ g e, S.Reach e → S.accept g e → S.Valid g

def Setting.IssuedSound (S : Setting G E) : Prop :=
  ∀ g e, S.issued e → S.accept g e → S.Valid g

def Setting.ForgedSound (S : Setting G E) : Prop :=
  ∀ g e, S.forge e → S.accept g e → S.Valid g

/-- The check is a proof checker: accepting is enough for the goal to
hold, whoever wrote the evidence. -/
def Setting.Checker (S : Setting G E) : Prop :=
  ∀ g e, S.accept g e → S.Valid g

/-- The check uses no secret: every evidence piac would accept for a goal
has a twin, accepted for the same goal, that the attacker can make. -/
def Setting.Keyless (S : Setting G E) : Prop :=
  ∀ g e, S.accept g e → ∃ e', S.forge e' ∧ S.accept g e'

/-- 1. Safe exactly when issued and forged evidence are each sound. -/
theorem safe_iff (S : Setting G E) :
    S.Safe ↔ S.IssuedSound ∧ S.ForgedSound := by
  constructor
  · intro h
    exact ⟨fun g e hi ha => h g e (Or.inl hi) ha,
           fun g e hf ha => h g e (Or.inr hf) ha⟩
  · rintro ⟨hi, hf⟩ g e hr ha
    cases hr with
    | inl h => exact hi g e h ha
    | inr h => exact hf g e h ha

/-- A proof checker is safe against every attacker. -/
theorem checker_safe (S : Setting G E) (h : S.Checker) : S.Safe :=
  fun g e _ ha => h g e ha

/-- 2. With no secret in the check, safe exactly when the check is a proof
checker. -/
theorem keyless_safe_iff (S : Setting G E) (hk : S.Keyless) :
    S.Safe ↔ S.Checker := by
  constructor
  · intro hs g e ha
    obtain ⟨e', hf, ha'⟩ := hk g e ha
    exact hs g e' (Or.inr hf) ha'
  · exact checker_safe S

/-- The contrapositive, as an attack: a keyless check that accepts some
evidence for a goal that does not hold is unsafe. -/
theorem keyless_unsafe (S : Setting G E) (hk : S.Keyless)
    (g : G) (e : E) (ha : S.accept g e) (hv : ¬ S.Valid g) : ¬ S.Safe := by
  intro hs
  exact hv ((keyless_safe_iff S hk).mp hs g e ha)

/-! ## Verdicts

A verdict names a goal by its hash, the solver that decided it by its
signature, and whether it was proved. This is the shape of a proof cache
entry (its file name is the goal hash), of ADR 0115's verdict files, and of
a Lean receipt (statement hash, toolchain, theorem). -/

/-- A hash. Only equality matters to the model. -/
abbrev Digest := Nat

structure Verdict where
  goal : Digest
  solver : Digest
  proved : Bool

/-- What piac knows: how it hashes a goal, and its own solver signature. -/
structure Piac (G : Type) where
  hash : G → Digest
  signature : Digest

/-- piac's check on a verdict: the hash of the goal it computed, its own
solver signature, and `proved`. -/
def Piac.acceptVerdict (P : Piac G) (g : G) (v : Verdict) : Prop :=
  v.goal = P.hash g ∧ v.solver = P.signature ∧ v.proved = true

/-- 3. Plain verdicts against an attacker who can write files. Every field
is public: the goal hash is computed from the source, and the solver
signature is printed by `piac --solver-signature`. -/
def plain (P : Piac G) (Valid : G → Prop) (issued : Verdict → Prop) :
    Setting G Verdict where
  Valid := Valid
  accept := P.acceptVerdict
  issued := issued
  forge := fun _ => True

theorem plain_keyless (P : Piac G) (Valid : G → Prop) (issued : Verdict → Prop) :
    (plain P Valid issued).Keyless :=
  fun _ e ha => ⟨e, trivial, ha⟩

/-- One goal that does not hold is enough: the attacker writes
`⟨hash g, signature, proved⟩`. The solver signature does not help. -/
theorem plain_unsafe (P : Piac G) (Valid : G → Prop) (issued : Verdict → Prop)
    (g : G) (hv : ¬ Valid g) : ¬ (plain P Valid issued).Safe := by
  apply keyless_unsafe _ (plain_keyless P Valid issued) g
    ⟨P.hash g, P.signature, true⟩
  · exact ⟨rfl, rfl, rfl⟩
  · exact hv

/-! ## Tagged verdicts

A verdict with a tag over its bytes, made with a key that only honest
provers hold (an Ed25519 signature, or an HMAC inside one organisation,
docs/provenance.md). -/

structure Tagged where
  verdict : Verdict
  tag : Nat

/-- The world the tagged scheme runs in. -/
structure TagWorld (G : Type) where
  piac : Piac G
  Valid : G → Prop
  /-- The tag the key holder makes for a verdict. -/
  mac : Verdict → Nat
  /-- What honest provers wrote. -/
  issued : Tagged → Prop
  /-- What the attacker can make on its own. -/
  forge : Tagged → Prop

def TagWorld.accept (W : TagWorld G) (g : G) (t : Tagged) : Prop :=
  W.piac.acceptVerdict g t.verdict ∧ t.tag = W.mac t.verdict

def TagWorld.setting (W : TagWorld G) : Setting G Tagged where
  Valid := W.Valid
  accept := W.accept
  issued := W.issued
  forge := W.forge

/-- (C4) Unforgeable: the attacker gets a correct tag only by copying one an
honest prover made. The symbolic form of EUF-CMA. -/
def TagWorld.Unforgeable (W : TagWorld G) : Prop :=
  ∀ t, W.forge t → t.tag = W.mac t.verdict → W.issued t

/-- (C3) Honest provers tag a proved verdict only after the solver with
piac's signature proved a goal with that hash, and that solver is sound:
some goal with the verdict's hash holds. -/
def TagWorld.HonestProvers (W : TagWorld G) : Prop :=
  ∀ t, W.issued t → t.verdict.solver = W.piac.signature →
    t.verdict.proved = true → ∃ g, W.piac.hash g = t.verdict.goal ∧ W.Valid g

/-- (C2) The hash binds the goal: two goals with one hash are the same. -/
def TagWorld.Binding (W : TagWorld G) : Prop :=
  ∀ g g', W.piac.hash g = W.piac.hash g' → g = g'

/-- 4. With binding, honest provers and an unforgeable tag, piac is safe.
(C1 is built in: `accept` is given the goal piac computed.) -/
theorem tagged_safe (W : TagWorld G) (hb : W.Binding) (hh : W.HonestProvers)
    (hu : W.Unforgeable) : W.setting.Safe := by
  intro g t hr ha
  obtain ⟨⟨hg, hs, hp⟩, htag⟩ := ha
  have hi : W.issued t := by
    cases hr with
    | inl h => exact h
    | inr h => exact hu t h htag
  obtain ⟨g', hg', hv⟩ := hh t hi hs hp
  have : g' = g := hb g' g (hg'.trans hg)
  subst this
  exact hv

/-- (C2) is necessary: a collision lets an honest proof of one goal pass for
another that does not hold. -/
theorem collision_unsafe (W : TagWorld G) (g g' : G)
    (hcoll : W.piac.hash g = W.piac.hash g') (hv : ¬ W.Valid g')
    (t : Tagged) (hi : W.issued t) (ha : W.accept g t) : ¬ W.setting.Safe := by
  intro hs
  apply hv
  apply hs g' t (Or.inl hi)
  obtain ⟨⟨hg, hsig, hp⟩, htag⟩ := ha
  exact ⟨⟨hg.trans hcoll, hsig, hp⟩, htag⟩

/-- (C3) is necessary: an honest-looking verdict from an unsound prover (one
an advisory should have revoked) is accepted for a goal that does not
hold. This is the general fact for any setting. -/
theorem unsound_prover_unsafe (S : Setting G E) (g : G) (e : E)
    (hi : S.issued e) (ha : S.accept g e) (hv : ¬ S.Valid g) : ¬ S.Safe :=
  fun hs => hv (hs g e (Or.inl hi) ha)

/-- (C4) is necessary: once the attacker can make the tag itself (the key
leaked, or ships inside piac where anyone can read it), the scheme is
keyless again, and one invalid goal makes it unsafe. -/
theorem leaked_key_unsafe (W : TagWorld G)
    (hleak : ∀ v, W.forge ⟨v, W.mac v⟩) (g : G) (hv : ¬ W.Valid g) :
    ¬ W.setting.Safe := by
  intro hs
  apply hv
  apply hs g ⟨⟨W.piac.hash g, W.piac.signature, true⟩,
    W.mac ⟨W.piac.hash g, W.piac.signature, true⟩⟩ (Or.inr (hleak _))
  exact ⟨⟨rfl, rfl, rfl⟩, rfl⟩

/-! ## Whose goal is checked

(C1): piac must check evidence against the goal it computed from the source.
If it checks against a goal the evidence names (a manifest beside the
verdicts, as ADR 0115's `PiaCompile` reads `PiaEncode`'s), the attacker
names a goal that holds and the evidence for it is genuine. -/

/-- piac takes a manifest's goal `m` in place of its own, and checks the
evidence against `m`. -/
def manifest (S : Setting G E) (forgeManifest : G → Prop) :
    Setting G (G × E) where
  Valid := S.Valid
  accept := fun _ me => S.accept me.1 me.2
  issued := fun me => S.issued me.2 ∧ forgeManifest me.1
  forge := fun me => S.forge me.2 ∧ forgeManifest me.1

/-- Even with a fully safe scheme underneath, one goal that holds and has
honest evidence, plus one goal that does not, breaks it, as soon as the
attacker can write the manifest. -/
theorem manifest_unsafe (S : Setting G E) (forgeManifest : G → Prop)
    (good bad : G) (e : E) (hi : S.issued e) (ha : S.accept good e)
    (hm : forgeManifest good) (hv : ¬ S.Valid bad) :
    ¬ (manifest S forgeManifest).Safe := by
  intro hs
  exact hv (hs bad (good, e) (Or.inl ⟨hi, hm⟩) ha)

/-! ## Checked certificates

5. A certificate that piac checks with a sound checker needs no key and no
trust in who wrote it. Solving the goal again is the trivial certificate;
a Lean proof term re-checked by Lean's kernel is another. -/

def checked (Valid : G → Prop) (check : G → E → Bool)
    (issued forge : E → Prop) : Setting G E where
  Valid := Valid
  accept := fun g e => check g e = true
  issued := issued
  forge := forge

theorem checked_safe (Valid : G → Prop) (check : G → E → Bool)
    (sound : ∀ g e, check g e = true → Valid g) (issued forge : E → Prop) :
    (checked Valid check issued forge).Safe :=
  checker_safe _ sound

/-! ## A concrete attack, evaluated

Goals are numbers; goal 1 does not hold. A plain verdict for it is
accepted. -/

example : ¬ (plain (G := Nat) ⟨id, 42⟩ (fun g => g ≠ 1) (fun _ => False)).Safe :=
  plain_unsafe _ _ _ 1 (by decide)

end Pia.Evidence

#print axioms Pia.Evidence.safe_iff
#print axioms Pia.Evidence.keyless_safe_iff
#print axioms Pia.Evidence.plain_unsafe
#print axioms Pia.Evidence.tagged_safe
#print axioms Pia.Evidence.collision_unsafe
#print axioms Pia.Evidence.unsound_prover_unsafe
#print axioms Pia.Evidence.leaked_key_unsafe
#print axioms Pia.Evidence.manifest_unsafe
#print axioms Pia.Evidence.checked_safe
