/-
Contract-directed relaxation (ADR 0107, docs/relaxation.md): a callee's
guarantees may be relaxed, at one caller, to what that caller's contract
needs, and the optimiser may then compile a cheaper callee for it.

```
let a (x) (y) : z ensures Pa ...
let b (x) : y requires Qb ensures Pb = a x x
```

b's proof uses a's `ensures` only to establish b's own. If a weaker
contract `D` for a still proves b, then any implementation of `D` will do
inside b: a clone of a compiled under a float licence, with checks b's
context rules out dropped, or a cheaper alternative a library offers.

The model is CallRule.lean's (the verifier's call rule with its termination
goals), with values of any type `V`, so a value may carry the state and
trace a call leaves as well as its result. This file proves:

1. `relax_verified`, `relax_sound`: if b proves against `D` in place of a's
   contract (the subsumption check), and a fresh clone `c` of a proves
   against `D` with a's rank and measure, then the program in which b calls
   `c` meets every contract: b's, and every other caller of a's, which
   still call a.
2. `identity_relaxes`: a's own body is always such a clone when `D` is
   weaker than a's contract, so the check never makes a proof fail.
3. `relax_iff_demand`, `post_entails_demand`: at one call site the weakest
   `D` that proves b is b's demand, `fun r => wp (k r) Q`; a's `ensures`
   always entails it, which is what "b's contract subsumes a's" means.
4. `no_weakest`: with two call sites there is no weakest relaxation. Two
   relaxations each prove b and their join does not: an error budget is
   split between the calls, and the split is a choice.
5. `functional_invisible`: where b's contract determines its result, the
   relaxed program returns what the original did. `relax_visible`: where
   it does not, the relaxed program returns another value that also meets
   b's contract, so the change is observable and must be asked for
   (ADR 0004).
6. `in_place_unsound`: relaxing a itself, instead of a clone, breaks
   another caller of a. `stale_fact`: the clone's result need not meet
   a's `ensures`, so facts at the call (ADR 0098, #684) must come from `D`.
7. `partial_clone_diverges`, `diverging_clone_rejected`: a clone proved for
   partial correctness alone may never return; the termination goal the
   verifier raises rejects it.
8. `boundary_complete`: every implementation proved to meet a boundary
   contract `B` is one relaxation away, at the boundary's call, so the
   programs relaxation reaches are exactly those proved to meet `B`.
9. `oracle_sound`, `oracle_verified`: a pipeline that takes candidates
   from any source (a heuristic, a search, an LLM) and keeps the first one a
   sound oracle accepts keeps every contract, whatever was suggested, and
   leaves a verified program to run again. `unsound_oracle_breaks`: an
   oracle that accepts without checking does not.
10. `relax_any_choice`: a clone that makes choices (samples, races, follows
   a seed) is a family of bodies; if each proves `D`, the program is
   verified under every choice. `Sample`: a deterministic "first element"
   relaxed to random sampling where the caller needs any element
   (`sample_verified`), giving different results on different choices
   (`sample_differs`).
-/

namespace Pia.Relax

/-- A function's name. -/
abbrev Fn := Nat

/-- A body, with its parameter substituted. `call g a k` runs `g a` and
continues with its result. Values are of any type `V`. -/
inductive Body (V : Type) where
  | ret : V → Body V
  | call : Fn → V → (V → Body V) → Body V

/-- A program: each function's body at each argument. -/
structure Program (V : Type) where
  body : Fn → V → Body V

/-- One function's contract. -/
structure Spec (V : Type) where
  pre : V → Prop
  post : V → V → Prop

/-- Every function's contract. -/
abbrev Contracts (V : Type) := Fn → Spec V

/-- Big-step runs: only runs that return. -/
inductive Exec {V : Type} (P : Program V) : Body V → V → Prop where
  | ret {v} : Exec P (.ret v) v
  | call {g a k r v} :
      Exec P (P.body g a) r → Exec P (k r) v → Exec P (.call g a k) v

/-- The call rule with its termination goal (CallRule.lean's `wpT`). -/
def wpT {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (me : Fn × V) : Body V → (V → Prop) → Prop
  | .ret v, Q => Q v
  | .call g a k, Q =>
      (C g).pre a ∧ R (g, a) me ∧ ∀ r, (C g).post a r → wpT C R me (k r) Q

/-- Every body proves its contract under the call rule. -/
def VerifiedT {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (P : Program V) : Prop :=
  ∀ f x, (C f).pre x → wpT C R (f, x) (P.body f x) ((C f).post x)

/-- The verifier's termination relation (CallRule.lean): a call goes to a
lower rank of the call graph's cycles, or within a cycle to a lower
measure. -/
def Descends {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int)
    (q p : Fn × V) : Prop :=
  rank q.1 < rank p.1 ∨
    (rank q.1 = rank p.1 ∧ 0 ≤ μ p.1 p.2 ∧ μ q.1 q.2 < μ p.1 p.2)

/-! ## The call rule's soundness, restated for values of any type -/

theorem lex_descends {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int) :
    WellFounded (Descends rank μ) := by
  let key : Fn × V → Nat × Nat := fun p => (rank p.1, (μ p.1 p.2 + 1).toNat)
  have wfLex : WellFounded (Prod.Lex (· < ·) (· < ·) : Nat × Nat → Nat × Nat → Prop) :=
    (Prod.lex Nat.lt_wfRel Nat.lt_wfRel).wf
  apply Subrelation.wf (r := InvImage (Prod.Lex (· < ·) (· < ·)) key) _ (InvImage.wf key wfLex)
  intro q p h
  simp only [InvImage, key]
  rcases h with h | ⟨heq, hnn, hlt⟩
  · exact Prod.Lex.left _ _ h
  · rw [heq]
    apply Prod.Lex.right
    omega

/-- Total correctness (CallRule.lean's `total_sound`). -/
theorem total_sound {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (wf : WellFounded R) (P : Program V) (hv : VerifiedT C R P) :
    ∀ f x, (C f).pre x → ∃ v, Exec P (P.body f x) v ∧ (C f).post x v := by
  intro f x
  refine wf.induction (C := fun p => (C p.1).pre p.2 →
      ∃ v, Exec P (P.body p.1 p.2) v ∧ (C p.1).post p.2 v) (f, x) ?_
  intro ⟨f, x⟩ ih hpre
  have key : ∀ b Q, wpT C R (f, x) b Q → ∃ v, Exec P b v ∧ Q v := by
    intro b
    induction b with
    | ret v => intro Q hw; exact ⟨v, Exec.ret, hw⟩
    | call g a k ihk =>
      intro Q hw
      obtain ⟨hpre', hR, hpost⟩ := hw
      obtain ⟨r, hr, hp⟩ := ih (g, a) hR hpre'
      obtain ⟨v, hk, hq⟩ := ihk r Q (hpost r hp)
      exact ⟨v, Exec.call hr hk, hq⟩
  exact key _ _ (hv f x hpre)

/-- Runs are deterministic. -/
theorem exec_det {V : Type} (P : Program V) :
    ∀ b v, Exec P b v → ∀ w, Exec P b w → v = w := by
  intro b v h
  induction h with
  | ret => intro w hw; cases hw; rfl
  | call _ _ ihg ihk =>
    intro w hw
    cases hw with
    | call hg' hk' =>
      have := ihg _ hg'
      subst this
      exact ihk _ hk'

/-- Every run of a verified program that returns meets its contract. -/
theorem partial_of_total {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (wf : WellFounded R) (P : Program V) (hv : VerifiedT C R P) :
    ∀ f x v, (C f).pre x → Exec P (P.body f x) v → (C f).post x v := by
  intro f x v hpre h
  obtain ⟨w, hw, hp⟩ := total_sound C R wf P hv f x hpre
  rw [exec_det P _ _ h _ hw]
  exact hp

/-! ## Clones, retargeted calls, and contracts that differ at one name -/

/-- `f` with the value at `c` replaced. -/
def upd {α : Type} (f : Fn → α) (c : Fn) (v : α) : Fn → α :=
  fun g => if g = c then v else f g

theorem upd_same {α : Type} (f : Fn → α) (c : Fn) (v : α) : upd f c v c = v := by
  simp [upd]

theorem upd_other {α : Type} (f : Fn → α) (c : Fn) (v : α) (g : Fn) (h : g ≠ c) :
    upd f c v g = f g := by
  simp [upd, h]

/-- The body with every call to `a` sent to `c` instead. -/
def Body.retarget {V : Type} (a c : Fn) : Body V → Body V
  | .ret v => .ret v
  | .call g x k => .call (if g = a then c else g) x (fun r => (k r).retarget a c)

/-- The body never calls `c`: `c` is a fresh name. -/
def NoCall {V : Type} (c : Fn) : Body V → Prop
  | .ret _ => True
  | .call g _ k => g ≠ c ∧ ∀ r, NoCall c (k r)

/-- The call rule on a body that never calls `c` sees nothing of `c`: not
its contract, and not where it sits in the termination order. -/
theorem wpT_congr {V : Type} (C C' : Contracts V) (R R' : Fn × V → Fn × V → Prop)
    (me me' : Fn × V) (c : Fn)
    (hC : ∀ g, g ≠ c → C' g = C g)
    (hR : ∀ g v, g ≠ c → (R' (g, v) me' ↔ R (g, v) me)) :
    ∀ b Q, NoCall c b → (wpT C' R' me' b Q ↔ wpT C R me b Q) := by
  intro b
  induction b with
  | ret v => intro Q _; exact Iff.rfl
  | call g a k ih =>
    intro Q ⟨hg, hk⟩
    simp only [wpT, hC g hg, hR g a hg]
    constructor
    · intro ⟨h1, h2, h3⟩
      exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).1 (h3 r hr)⟩
    · intro ⟨h1, h2, h3⟩
      exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).2 (h3 r hr)⟩

/-- Calling the clone `c` under its contract `D` is calling `a` under `D`:
b's proof with its calls sent to `c` is b's proof with a's contract
replaced by `D` at b's calls, which is the check the compiler runs. -/
theorem wpT_retarget {V : Type} (C C' : Contracts V) (R R' : Fn × V → Fn × V → Prop)
    (me : Fn × V) (a c : Fn) (D : Spec V) (hca : c ≠ a)
    (hCc : C' c = D) (hC : ∀ g, g ≠ c → C' g = C g)
    (hRc : ∀ v, R' (c, v) me ↔ R (a, v) me)
    (hR : ∀ g v, g ≠ c → (R' (g, v) me ↔ R (g, v) me)) :
    ∀ b Q, NoCall c b →
      (wpT C' R' me (b.retarget a c) Q ↔ wpT (upd C a D) R me b Q) := by
  intro b
  induction b with
  | ret v => intro Q _; exact Iff.rfl
  | call g x k ih =>
    intro Q ⟨hg, hk⟩
    by_cases hga : g = a
    · subst hga
      simp only [Body.retarget, ite_true, wpT, hCc, hRc, upd_same]
      constructor
      · intro ⟨h1, h2, h3⟩
        exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).1 (h3 r hr)⟩
      · intro ⟨h1, h2, h3⟩
        exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).2 (h3 r hr)⟩
    · simp only [Body.retarget, hga, ite_false, wpT, hC g hg, hR g x hg,
        upd_other C a D g hga]
      constructor
      · intro ⟨h1, h2, h3⟩
        exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).1 (h3 r hr)⟩
      · intro ⟨h1, h2, h3⟩
        exact ⟨h1, h2, fun r hr => (ih r Q (hk r)).2 (h3 r hr)⟩

/-! ## 1. Relaxing a callee at one caller is sound -/

/-- The program after relaxation: b's calls to a go to the clone `c`, whose
body is `impl`. Every other function, a included, is unchanged. -/
def relaxed {V : Type} (P : Program V) (a b c : Fn) (impl : V → Body V) :
    Program V :=
  ⟨upd (upd P.body b (fun x => (P.body b x).retarget a c)) c impl⟩

/-- The contracts after relaxation: the clone's is `D`. -/
def relaxedC {V : Type} (C : Contracts V) (c : Fn) (D : Spec V) : Contracts V :=
  upd C c D

/-- The clone sits where a sits in the termination order: a's rank, a's
measure. -/
def relaxedR {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int) (a c : Fn) :
    Fn × V → Fn × V → Prop :=
  Descends (upd rank c (rank a)) (upd μ c (μ a))

theorem relaxedR_other {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int) (a c : Fn)
    (g f : Fn) (v x : V) (hg : g ≠ c) (hf : f ≠ c) :
    relaxedR rank μ a c (g, v) (f, x) ↔ Descends rank μ (g, v) (f, x) := by
  simp only [relaxedR, Descends, upd_other _ _ _ _ hg, upd_other _ _ _ _ hf]

theorem relaxedR_clone_callee {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int)
    (a c f : Fn) (v x : V) (hf : f ≠ c) :
    relaxedR rank μ a c (c, v) (f, x) ↔ Descends rank μ (a, v) (f, x) := by
  simp only [relaxedR, Descends, upd_same, upd_other _ _ _ _ hf]

theorem relaxedR_clone_caller {V : Type} (rank : Fn → Nat) (μ : Fn → V → Int)
    (a c g : Fn) (v x : V) (hg : g ≠ c) :
    relaxedR rank μ a c (g, v) (c, x) ↔ Descends rank μ (g, v) (a, x) := by
  simp only [relaxedR, Descends, upd_same, upd_other _ _ _ _ hg]

/-- **Relaxation keeps the program verified.** Given

- a verified program;
- `hsub`, the subsumption check: b proves its own contract when its calls
  to a are taken on `D` instead of a's contract;
- `himpl`: a clone body proves `D`, with the clone at a's place in the
  termination order;

the program where b calls the clone is verified: every function keeps its
contract, b and the other callers of a included, and the clone meets
`D`. The result is again a program verified under a `Descends` order, so
relaxations compose: apply the theorem once per call edge. -/
theorem relax_verified {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (D : Spec V) (impl : V → Body V)
    (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (hsub : ∀ x, (C b).pre x →
      wpT (upd C a D) (Descends rank μ) (b, x) (P.body b x) ((C b).post x))
    (himpl : ∀ x, D.pre x →
      wpT (relaxedC C c D) (relaxedR rank μ a c) (c, x) (impl x) (D.post x)) :
    VerifiedT (relaxedC C c D) (relaxedR rank μ a c) (relaxed P a b c impl) := by
  intro f x hpre
  by_cases hfc : f = c
  · subst hfc
    simp only [relaxedC, upd_same] at hpre ⊢
    simp only [relaxed, upd_same]
    exact himpl x hpre
  · have hCf : relaxedC C c D f = C f := upd_other C c D f hfc
    rw [hCf] at hpre ⊢
    have hbody : (relaxed P a b c impl).body f =
        upd P.body b (fun x => (P.body b x).retarget a c) f := by
      simp only [relaxed, upd_other _ _ _ f hfc]
    rw [hbody]
    by_cases hfb : f = b
    · subst hfb
      simp only [upd_same]
      refine (wpT_retarget C (relaxedC C c D) (Descends rank μ) (relaxedR rank μ a c)
        (f, x) a c D hca (upd_same C c D) (fun g hg => upd_other C c D g hg)
        (fun v => relaxedR_clone_callee rank μ a c f v x hfc)
        (fun g v hg => relaxedR_other rank μ a c g f v x hg hfc)
        (P.body f x) _ (hfresh f x)).2 ?_
      exact hsub x hpre
    · simp only [upd_other _ _ _ f hfb]
      refine (wpT_congr C (relaxedC C c D) (Descends rank μ) (relaxedR rank μ a c)
        (f, x) (f, x) c (fun g hg => upd_other C c D g hg)
        (fun g v hg => relaxedR_other rank μ a c g f v x hg hfc)
        (P.body f x) _ (hfresh f x)).2 ?_
      exact hv f x hpre

/-- **Soundness.** In the relaxed program every function but the clone,
called within its precondition, returns and meets its original contract. -/
theorem relax_sound {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (D : Spec V) (impl : V → Body V)
    (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (hsub : ∀ x, (C b).pre x →
      wpT (upd C a D) (Descends rank μ) (b, x) (P.body b x) ((C b).post x))
    (himpl : ∀ x, D.pre x →
      wpT (relaxedC C c D) (relaxedR rank μ a c) (c, x) (impl x) (D.post x)) :
    ∀ f x, f ≠ c → (C f).pre x →
      ∃ v, Exec (relaxed P a b c impl) ((relaxed P a b c impl).body f x) v ∧
        (C f).post x v := by
  intro f x hfc hpre
  have hv' := relax_verified C rank μ P hv a b c D impl hca hcb hfresh hsub himpl
  have := total_sound _ _ (lex_descends _ _) _ hv' f x
  simp only [relaxedC, upd_other C c D f hfc] at this
  exact this hpre

/-! ## 2. Doing nothing is always a relaxation -/

/-- `D` is weaker than a's contract where b calls: a stronger precondition
(b's context at the call, such as `x = y` for `a x x`) and a weaker
postcondition. a's contract refines `D` in CallRule.lean's sense. -/
def Weakens {V : Type} (A D : Spec V) : Prop :=
  (∀ v, D.pre v → A.pre v) ∧ (∀ v r, D.pre v → A.post v r → D.post v r)

theorem wpT_mono {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (me : Fn × V) : ∀ b (Q Q' : V → Prop), (∀ v, Q v → Q' v) →
      wpT C R me b Q → wpT C R me b Q' := by
  intro b
  induction b with
  | ret v => intro Q Q' h hw; exact h v hw
  | call g a k ih =>
    intro Q Q' h ⟨h1, h2, h3⟩
    exact ⟨h1, h2, fun r hr => ih r Q Q' h (h3 r hr)⟩

/-- a's own body, unchanged, is a clone that meets any `D` a's contract
refines. So relaxation never costs a proof: the compiler can always fall
back to calling a. -/
theorem identity_relaxes {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a c : Fn) (D : Spec V) (hfresh : ∀ f x, NoCall c (P.body f x))
    (hw : Weakens (C a) D) :
    ∀ x, D.pre x →
      wpT (relaxedC C c D) (relaxedR rank μ a c) (c, x) (P.body a x) (D.post x) := by
  intro x hpre
  have h := hv a x (hw.1 x hpre)
  have h' := wpT_mono C (Descends rank μ) (a, x) (P.body a x) _ _
    (fun r hr => hw.2 x r hpre hr) h
  exact (wpT_congr C (relaxedC C c D) (Descends rank μ) (relaxedR rank μ a c)
    (a, x) (c, x) c (fun g hg => upd_other C c D g hg)
    (fun g v hg => relaxedR_clone_caller rank μ a c g v x hg)
    (P.body a x) _ (hfresh a x)).2 h'

/-! ## 3. At one call site, what b needs is its demand -/

/-- What the rest of b, after a call that returns `r`, needs of `r` to
establish `Q`. -/
def demand {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (me : Fn × V) (k : V → Body V) (Q : V → Prop) : V → Prop :=
  fun r => wpT C R me (k r) Q

/-- A relaxation `D` of a call `a v` proves b exactly when `D`'s
precondition holds at the call and `D`'s postcondition entails the demand.
So the weakest postcondition `D` may have is the demand itself. -/
theorem relax_iff_demand {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (me : Fn × V) (a : Fn) (v : V) (k : V → Body V) (Q : V → Prop) (D : Spec V)
    (hk : ∀ r, NoCall a (k r)) :
    wpT (upd C a D) R me (.call a v k) Q ↔
      D.pre v ∧ R (a, v) me ∧ ∀ r, D.post v r → demand C R me k Q r := by
  simp only [wpT, upd_same, demand]
  constructor
  · intro ⟨h1, h2, h3⟩
    refine ⟨h1, h2, fun r hr => ?_⟩
    exact (wpT_congr C (upd C a D) R R me me a (fun g hg => upd_other C a D g hg)
      (fun _ _ _ => Iff.rfl) (k r) Q (hk r)).1 (h3 r hr)
  · intro ⟨h1, h2, h3⟩
    refine ⟨h1, h2, fun r hr => ?_⟩
    exact (wpT_congr C (upd C a D) R R me me a (fun g hg => upd_other C a D g hg)
      (fun _ _ _ => Iff.rfl) (k r) Q (hk r)).2 (h3 r hr)

/-- **a's `ensures` entails b's demand.** If b proves with a's own
contract, every result a's postcondition allows is one b's demand allows:
b's contract subsumes a's at the call, and the space between the two is
what the optimiser may use. -/
theorem post_entails_demand {V : Type} (C : Contracts V) (R : Fn × V → Fn × V → Prop)
    (me : Fn × V) (a : Fn) (v : V) (k : V → Body V) (Q : V → Prop)
    (h : wpT C R me (.call a v k) Q) :
    ∀ r, (C a).post v r → demand C R me k Q r :=
  fun r hr => h.2.2 r hr

/-! ## 4. Two calls: no weakest relaxation -/

namespace Budget

/-- `b () = c1 0 + c2 0` with `ensures 0 <= result <= 2`, both calls to
clones of the same `a`. Function 0 is b, 1 and 2 the clones. -/
def body : Body Int :=
  .call 1 0 (fun r1 => .call 2 0 (fun r2 => .ret (r1 + r2)))

def Q : Int → Prop := fun r => 0 ≤ r ∧ r ≤ 2

/-- The clones' contracts: `lo1 <= r <= hi1` and `lo2 <= r <= hi2`. -/
def contracts (hi1 hi2 : Int) : Contracts Int := fun g =>
  if g = 1 then ⟨fun _ => True, fun _ r => 0 ≤ r ∧ r ≤ hi1⟩
  else if g = 2 then ⟨fun _ => True, fun _ r => 0 ≤ r ∧ r ≤ hi2⟩
  else ⟨fun _ => True, fun _ _ => True⟩

def anywhere : Fn × Int → Fn × Int → Prop := fun _ _ => True

theorem proves (hi1 hi2 : Int) (h : hi1 + hi2 ≤ 2) :
    wpT (contracts hi1 hi2) anywhere (0, 0) body Q := by
  simp only [body, wpT, contracts, anywhere, Q]
  refine ⟨trivial, trivial, fun r1 hr1 => ⟨trivial, trivial, fun r2 hr2 => ?_⟩⟩
  simp at hr1 hr2
  omega

theorem fails (hi1 hi2 : Int) (h1 : 0 ≤ hi1) (h2 : 0 ≤ hi2) (h : 2 < hi1 + hi2) :
    ¬ wpT (contracts hi1 hi2) anywhere (0, 0) body Q := by
  simp only [body, wpT, contracts, anywhere, Q]
  intro ⟨_, _, hk⟩
  have := (hk hi1 (by simp; omega)).2.2 hi2 (by simp; omega)
  omega

end Budget

/-- The error budget of b's contract can go to either call, and both
relaxations prove b, but their join, each call taking the whole budget,
does not. There is no weakest relaxation of two calls at once; the
compiler has to choose a split. -/
theorem no_weakest :
    wpT (Budget.contracts 2 0) Budget.anywhere (0, 0) Budget.body Budget.Q ∧
      wpT (Budget.contracts 0 2) Budget.anywhere (0, 0) Budget.body Budget.Q ∧
      ¬ wpT (Budget.contracts 2 2) Budget.anywhere (0, 0) Budget.body Budget.Q :=
  ⟨Budget.proves 2 0 (by decide), Budget.proves 0 2 (by decide),
    Budget.fails 2 2 (by decide) (by decide) (by decide)⟩

/-! ## 5. When the relaxation can be seen -/

/-- b's contract determines its result at `x`. -/
def Functional {V : Type} (S : Spec V) (x : V) : Prop :=
  ∀ v w, S.post x v → S.post x w → v = w

/-- **Invisible where b's contract is functional.** If b's postcondition
determines its result (and a value can carry the state and trace a call
leaves, so "result" covers its effects), the relaxed program returns
exactly what the original did. Such a relaxation is an optimisation in
the ordinary sense, like ADR 0098's facts. -/
theorem functional_invisible {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (D : Spec V) (impl : V → Body V)
    (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (hsub : ∀ x, (C b).pre x →
      wpT (upd C a D) (Descends rank μ) (b, x) (P.body b x) ((C b).post x))
    (himpl : ∀ x, D.pre x →
      wpT (relaxedC C c D) (relaxedR rank μ a c) (c, x) (impl x) (D.post x))
    (x : V) (hpre : (C b).pre x) (hfun : Functional (C b) x) :
    ∀ v w, Exec P (P.body b x) v →
      Exec (relaxed P a b c impl) ((relaxed P a b c impl).body b x) w → v = w := by
  intro v w hv0 hw0
  have hpv := partial_of_total C _ (lex_descends rank μ) P hv b x v hpre hv0
  have hv' := relax_verified C rank μ P hv a b c D impl hca hcb hfresh hsub himpl
  have hpw := partial_of_total _ _ (lex_descends _ _) _ hv' b x w
  simp only [relaxedC, upd_other C c D b (Ne.symm hcb)] at hpw
  exact hfun v w hpv (hpw hpre hw0)

namespace Visible

/-- `a v = v` with `ensures result = v`; `b x = a x` with
`requires x >= 0 ensures result >= 0`; `d x = a x` with
`ensures result = x`. The clone `c v = 0`, with `D` =
`requires v >= 0 ensures result >= 0`, is b's demand. Functions: a = 0,
b = 1, d = 2, c = 3. -/
def prog : Program Int where
  body
    | 0, v => .ret v
    | 1, x => .call 0 x .ret
    | 2, x => .call 0 x .ret
    | _, _ => .ret 0

def contracts : Contracts Int
  | 0 => ⟨fun _ => True, fun v r => r = v⟩
  | 1 => ⟨fun x => 0 ≤ x, fun _ r => 0 ≤ r⟩
  | 2 => ⟨fun _ => True, fun x r => r = x⟩
  | _ => ⟨fun v => 0 ≤ v, fun _ r => 0 ≤ r⟩

def clone : Int → Body Int := fun _ => .ret 0

/-- b relaxed: its call goes to the clone. -/
def relaxedProg : Program Int := relaxed prog 0 1 3 clone

/-- a relaxed in place: every caller of a gets the clone's body. -/
def inPlace : Program Int := ⟨upd prog.body 0 clone⟩

def rank : Fn → Nat
  | 1 => 1
  | 2 => 1
  | _ => 0

def μ : Fn → Int → Int := fun _ _ => 0

/-- The example is an instance of `relax_verified`: the original program is
verified, b proves with `D` for a, and the clone proves `D`. -/
theorem is_instance :
    VerifiedT contracts (Descends rank μ) prog ∧
      VerifiedT (relaxedC contracts 3 (contracts 3)) (relaxedR rank μ 0 3) relaxedProg := by
  have hv : VerifiedT contracts (Descends rank μ) prog := by
    intro f x hpre
    match f, hpre with
    | 0, _ => exact rfl
    | 1, hpre =>
      refine ⟨trivial, Or.inl (show (0 : Nat) < 1 by decide), fun r hr => ?_⟩
      have hr' : r = x := hr
      have hp' : 0 ≤ x := hpre
      show 0 ≤ r
      omega
    | 2, _ => exact ⟨trivial, Or.inl (show (0 : Nat) < 1 by decide), fun r hr => hr⟩
    | n + 3, _ => show (0 : Int) ≤ 0; decide
  refine ⟨hv, relax_verified contracts rank μ prog hv 0 1 3 (contracts 3) clone
    (by decide) (by decide) ?_ ?_ ?_⟩
  · intro f x
    match f with
    | 0 => trivial
    | 1 => exact ⟨by decide, fun _ => trivial⟩
    | 2 => exact ⟨by decide, fun _ => trivial⟩
    | n + 3 => trivial
  · intro x hpre
    exact ⟨hpre, Or.inl (show (0 : Nat) < 1 by decide), fun r hr => hr⟩
  · intro x _
    show (0 : Int) ≤ 0
    decide

end Visible

/-- **Visible where it is not.** b's contract allows any non-negative
result. The original b returns 5 at 5, the relaxed b returns 0, and both
meet b's contract: the relaxation changes what the program prints. -/
theorem relax_visible :
    Exec Visible.prog (Visible.prog.body 1 5) 5 ∧
      Exec Visible.relaxedProg (Visible.relaxedProg.body 1 5) 0 ∧
      (Visible.contracts 1).post 5 5 ∧ (Visible.contracts 1).post 5 0 := by
  refine ⟨Exec.call Exec.ret Exec.ret, ?_, ?_, ?_⟩
  · show Exec Visible.relaxedProg (Body.call 3 5 (fun r => (Body.ret r).retarget 0 3)) 0
    exact Exec.call Exec.ret Exec.ret
  · show (0 : Int) ≤ 5; decide
  · show (0 : Int) ≤ 0; decide

/-- **Relaxing a itself is unsound.** With a's body replaced by the clone's,
b still meets its contract, but d, another caller of a, returns 0 at 5
where its contract says 5. The relaxation is per caller, so a is cloned. -/
theorem in_place_unsound :
    Exec Visible.inPlace (Visible.inPlace.body 2 5) 0 ∧
      ¬ (Visible.contracts 2).post 5 0 := by
  refine ⟨?_, ?_⟩
  · show Exec Visible.inPlace (Body.call 0 5 Body.ret) 0
    exact Exec.call Exec.ret Exec.ret
  · show ¬ ((0 : Int) = 5); decide

/-- **Facts at the call come from `D`.** The clone's result need not meet
a's `ensures`: here it is 0 where a's would be 5. A fact emitted from a's
`ensures` at b's call (#684, ADR 0076 section 6), as an `llvm.assume`,
would be false, which in LLVM is undefined behaviour. -/
theorem stale_fact :
    Exec Visible.relaxedProg (Visible.relaxedProg.body 3 5) 0 ∧
      ¬ (Visible.contracts 0).post 5 0 := by
  refine ⟨?_, ?_⟩
  · show Exec Visible.relaxedProg (Body.ret 0) 0
    exact Exec.ret
  · show ¬ ((0 : Int) = 5); decide

/-! ## 6. The clone must terminate -/

namespace Loop

/-- A clone that calls itself forever: `c v = c v`. -/
def prog (c : Fn) (P : Program Int) : Program Int :=
  ⟨upd P.body c (fun v => .call c v .ret)⟩

/-- The call rule without the termination goal (CallRule.lean's `wp`). -/
def wp (C : Contracts Int) : Body Int → (Int → Prop) → Prop
  | .ret v, Q => Q v
  | .call g a k, Q => (C g).pre a ∧ ∀ r, (C g).post a r → wp C (k r) Q

end Loop

/-- **A partial proof is not enough.** The looping clone proves any `D`
for partial correctness, yet no call to it returns, so b would never
return either. -/
theorem partial_clone_diverges (C : Contracts Int) (P : Program Int) (c : Fn)
    (v : Int) (hpre : (C c).pre v) :
    Loop.wp C (.call c v .ret) ((C c).post v) ∧
      ∀ w, ¬ Exec (Loop.prog c P) ((Loop.prog c P).body c v) w := by
  refine ⟨⟨hpre, fun r hr => hr⟩, ?_⟩
  have key : ∀ b w, Exec (Loop.prog c P) b w → ∀ u, b = .call c u .ret → False := by
    intro b w h
    induction h with
    | ret => intro u hb; cases hb
    | @call g a k r v' hg hk ihg ihk =>
      intro u hb
      cases hb
      apply ihg a
      simp [Loop.prog, upd_same]
  intro w h
  have hb : (Loop.prog c P).body c v = .call c v .ret := by
    simp [Loop.prog, upd_same]
  rw [hb] at h
  exact key _ _ h v rfl

/-- **The termination goal rejects it.** Under the verifier's order a
function cannot call itself at the same argument, whatever its rank and
measure, so the looping clone does not prove. -/
theorem diverging_clone_rejected (C : Contracts Int) (rank : Fn → Nat)
    (μ : Fn → Int → Int) (c : Fn) (v : Int) (Q : Int → Prop) :
    ¬ wpT C (Descends rank μ) (c, v) (.call c v .ret) Q := by
  intro ⟨_, hR, _⟩
  rcases hR with h | ⟨_, _, h⟩ <;> omega



/-! ## 8. Every program that meets the boundary contract is one step away

Take a boundary function `root` whose body just calls the subprogram `b`,
and whose contract `B` is the higher-level one. Relaxing that one call with
`D = B` reaches every implementation proved to meet `B`, whatever its
structure, and `relax_sound` says every program reached meets `B`. So the
programs reachable by relaxation are exactly the programs proved to meet
`B`: the space a sequence of relaxations can explore is the whole space of
valid programs at the boundary, not a part of it. -/

/-- **Completeness at the boundary.** For every clone body proved to meet
the boundary's contract, relaxing the boundary's call to `b` gives a
verified program whose boundary runs that body. -/
theorem boundary_complete {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (root b c : Fn) (hcb : c ≠ b) (hcr : c ≠ root)
    (hfresh : ∀ f x, NoCall c (P.body f x))
    (hbody : ∀ x, P.body root x = .call b x .ret)
    (hR : ∀ x, Descends rank μ (b, x) (root, x))
    (impl : V → Body V)
    (himpl : ∀ x, (C root).pre x →
      wpT (relaxedC C c (C root)) (relaxedR rank μ b c) (c, x) (impl x) ((C root).post x)) :
    VerifiedT (relaxedC C c (C root)) (relaxedR rank μ b c) (relaxed P b root c impl) ∧
      ∀ x, (relaxed P b root c impl).body root x = .call c x (fun r => .ret r) := by
  refine ⟨relax_verified C rank μ P hv b root c (C root) impl hcb hcr hfresh ?_ himpl, ?_⟩
  · intro x hpre
    rw [hbody x]
    simp only [wpT, upd_same]
    exact ⟨hpre, hR x, fun r hr => hr⟩
  · intro x
    simp only [relaxed, upd_other _ _ _ root (Ne.symm hcr), upd_same, hbody x,
      Body.retarget, ite_true]

/-! ## 9. An untrusted source of suggestions and a sound oracle

Who proposes a relaxation does not matter to soundness. A suggester (a
heuristic, a search, an LLM) proposes candidates, each a contract `D` and a
clone body; an oracle answers yes or no for each. If the oracle is sound
(yes means both the subsumption goal and the clone's goals hold), then
whatever the suggester proposes, adversarial or wrong, the program the
pipeline produces keeps every contract. The oracle need not be complete: a
"no" or a timeout only costs an optimisation, because the pipeline falls
back to calling `a`. In Pia the oracle is the verifier, or a proof
checker for a certificate the suggester supplies. -/

/-- A suggested relaxation: a weaker contract for `a`, and a clone body. -/
structure Candidate (V : Type) where
  D : Spec V
  impl : V → Body V

/-- What a candidate must satisfy: the subsumption goal and the clone's
goals, the hypotheses of `relax_verified`. -/
def Acceptable {V : Type} (C : Contracts V) (rank : Fn → Nat) (μ : Fn → V → Int)
    (P : Program V) (a b c : Fn) (s : Candidate V) : Prop :=
  (∀ x, (C b).pre x →
      wpT (upd C a s.D) (Descends rank μ) (b, x) (P.body b x) ((C b).post x)) ∧
    (∀ x, s.D.pre x →
      wpT (relaxedC C c s.D) (relaxedR rank μ a c) (c, x) (s.impl x) (s.D.post x))

/-- An oracle is sound when every candidate it accepts is acceptable. It
may reject acceptable candidates. -/
def SoundOracle {V : Type} (C : Contracts V) (rank : Fn → Nat) (μ : Fn → V → Int)
    (P : Program V) (a b c : Fn) (check : Candidate V → Bool) : Prop :=
  ∀ s, check s = true → Acceptable C rank μ P a b c s

/-- The first suggestion the oracle accepts, if any: a budget is a finite
list of suggestions. -/
def choose {V : Type} (check : Candidate V → Bool) : List (Candidate V) → Option (Candidate V)
  | [] => none
  | s :: ss => if check s then some s else choose check ss

theorem choose_accepted {V : Type} (check : Candidate V → Bool) :
    ∀ ss s, choose check ss = some s → check s = true := by
  intro ss
  induction ss with
  | nil => intro s h; cases h
  | cons t ts ih =>
    intro s h
    by_cases ht : check t = true
    · simp only [choose, ht, ite_true, Option.some.injEq] at h
      subst h
      exact ht
    · simp only [choose, ht] at h
      exact ih s h

/-- The pipeline: relax b's call to the clone of the first accepted
suggestion, or leave the program as it is. -/
def pipeline {V : Type} (P : Program V) (a b c : Fn) (check : Candidate V → Bool)
    (ss : List (Candidate V)) : Program V :=
  match choose check ss with
  | some s => relaxed P a b c s.impl
  | none => P

/-- **Any suggester, a sound oracle: every contract holds.** For every list
of suggestions, whatever produced it, every function but the clone meets
its original contract in the program the pipeline returns. -/
theorem oracle_sound {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (check : Candidate V → Bool) (hsound : SoundOracle C rank μ P a b c check)
    (ss : List (Candidate V)) :
    ∀ f x, f ≠ c → (C f).pre x →
      ∃ v, Exec (pipeline P a b c check ss) ((pipeline P a b c check ss).body f x) v ∧
        (C f).post x v := by
  intro f x hfc hpre
  unfold pipeline
  cases h : choose check ss with
  | none => exact total_sound C _ (lex_descends rank μ) P hv f x hpre
  | some s =>
    obtain ⟨hsub, himpl⟩ := hsound s (choose_accepted check ss s h)
    exact relax_sound C rank μ P hv a b c s.D s.impl hca hcb hfresh hsub himpl f x hfc hpre

/-- And the result is again a verified program under a `Descends` order
whose contracts agree with the original's everywhere but the clone, so the
pipeline can run again on the next call edge. -/
theorem oracle_verified {V : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (check : Candidate V → Bool) (hsound : SoundOracle C rank μ P a b c check)
    (ss : List (Candidate V)) :
    ∃ (C' : Contracts V) (rank' : Fn → Nat) (μ' : Fn → V → Int),
      VerifiedT C' (Descends rank' μ') (pipeline P a b c check ss) ∧
        ∀ f, f ≠ c → C' f = C f := by
  unfold pipeline
  cases h : choose check ss with
  | none => exact ⟨C, rank, μ, hv, fun _ _ => rfl⟩
  | some s =>
    obtain ⟨hsub, himpl⟩ := hsound s (choose_accepted check ss s h)
    exact ⟨relaxedC C c s.D, upd rank c (rank a), upd μ c (μ a),
      relax_verified C rank μ P hv a b c s.D s.impl hca hcb hfresh hsub himpl,
      fun f hf => upd_other C c s.D f hf⟩

/-- **The oracle has to be sound; the suggester does not.** An oracle that
accepts whatever it is shown (an LLM asked "is this fine?", with nothing
checking its answer) lets through a clone that returns -1 for the example
of section 5, and b, whose contract says `result >= 0`, returns -1. -/
theorem unsound_oracle_breaks :
    let bad : Candidate Int := ⟨Visible.contracts 3, fun _ => .ret (-1)⟩
    let P' := pipeline Visible.prog 0 1 3 (fun _ => true) [bad]
    Exec P' (P'.body 1 5) (-1) ∧ ¬ (Visible.contracts 1).post 5 (-1) := by
  refine ⟨?_, ?_⟩
  · show Exec (relaxed Visible.prog 0 1 3 (fun _ => .ret (-1)))
      (Body.call 3 5 (fun r => (Body.ret r).retarget 0 3)) (-1)
    exact Exec.call Exec.ret Exec.ret
  · show ¬ ((0 : Int) ≤ -1); decide


-- The proofs use only Lean's own axioms; CI fails on `sorryAx`.
/-! ## 10. A clone may make choices: non-determinism the caller tolerates -/

/-- **Any choice will do.** A clone that samples, races threads, or follows
a hash seed is a family of bodies, one for each choice `ω` (a random tape,
a schedule, a seed). If every member proves `D`, the relaxed program is
verified whichever choice is made, so a caller whose contract allows
several results is correct under every one of them. -/
theorem relax_any_choice {V Ω : Type} (C : Contracts V) (rank : Fn → Nat)
    (μ : Fn → V → Int) (P : Program V) (hv : VerifiedT C (Descends rank μ) P)
    (a b c : Fn) (D : Spec V) (impl : Ω → V → Body V)
    (hca : c ≠ a) (hcb : c ≠ b) (hfresh : ∀ f x, NoCall c (P.body f x))
    (hsub : ∀ x, (C b).pre x →
      wpT (upd C a D) (Descends rank μ) (b, x) (P.body b x) ((C b).post x))
    (himpl : ∀ ω x, D.pre x →
      wpT (relaxedC C c D) (relaxedR rank μ a c) (c, x) (impl ω x) (D.post x)) :
    ∀ ω, VerifiedT (relaxedC C c D) (relaxedR rank μ a c) (relaxed P a b c (impl ω)) :=
  fun ω => relax_verified C rank μ P hv a b c D (impl ω) hca hcb hfresh hsub (himpl ω)

namespace Sample

/-- `a x = 0` with `ensures result = 0`: a deterministic choice, the first
element of the set {0, 1, 2}. `b x = a x` with `ensures 0 <= result < 3`:
b needs some element, any one. The clone samples: `c x = ω mod 3` for a
random `ω`. Functions: a = 0, b = 1, c = 3. -/
def prog : Program Int where
  body
    | 0, _ => .ret 0
    | 1, x => .call 0 x .ret
    | _, _ => .ret 0

def inSet : Int → Int → Prop := fun _ r => 0 ≤ r ∧ r < 3

def contracts : Contracts Int
  | 0 => ⟨fun _ => True, fun _ r => r = 0⟩
  | _ => ⟨fun _ => True, inSet⟩

def sample (ω : Int) : Int → Body Int := fun _ => .ret (ω % 3)

def rank : Fn → Nat
  | 1 => 1
  | _ => 0

def μ : Fn → Int → Int := fun _ _ => 0

theorem verified : VerifiedT contracts (Descends rank μ) prog := by
  intro f x hpre
  match f, hpre with
  | 0, _ => exact rfl
  | 1, _ =>
    refine ⟨trivial, Or.inl (show (0 : Nat) < 1 by decide), fun r hr => ?_⟩
    have hr' : r = 0 := hr
    show 0 ≤ r ∧ r < 3
    omega
  | n + 2, _ => show (0 : Int) ≤ 0 ∧ (0 : Int) < 3; decide

/-- **Sampling is a relaxation.** For every random choice, b calling the
sampling clone is verified. -/
theorem sample_verified :
    ∀ ω, VerifiedT (relaxedC contracts 3 (contracts 3)) (relaxedR rank μ 0 3)
      (relaxed prog 0 1 3 (sample ω)) := by
  refine relax_any_choice contracts rank μ prog verified 0 1 3 (contracts 3) sample
    (by decide) (by decide) ?_ ?_ ?_
  · intro f x
    match f with
    | 0 => trivial
    | 1 => exact ⟨by decide, fun _ => trivial⟩
    | n + 2 => trivial
  · intro x _
    exact ⟨trivial, Or.inl (show (0 : Nat) < 1 by decide), fun r hr => hr⟩
  · intro ω x _
    show 0 ≤ ω % 3 ∧ ω % 3 < 3
    omega

/-- **And it is non-deterministic.** Two choices give b two different
results, both within b's contract, where the original always gives 0. -/
theorem sample_differs :
    Exec (relaxed prog 0 1 3 (sample 1)) ((relaxed prog 0 1 3 (sample 1)).body 1 7) 1 ∧
      Exec (relaxed prog 0 1 3 (sample 2)) ((relaxed prog 0 1 3 (sample 2)).body 1 7) 2 ∧
      inSet 7 1 ∧ inSet 7 2 := by
  refine ⟨?_, ?_, ?_, ?_⟩
  · show Exec (relaxed prog 0 1 3 (sample 1)) (Body.call 3 7 (fun r => (Body.ret r).retarget 0 3)) 1
    exact Exec.call Exec.ret Exec.ret
  · show Exec (relaxed prog 0 1 3 (sample 2)) (Body.call 3 7 (fun r => (Body.ret r).retarget 0 3)) 2
    exact Exec.call Exec.ret Exec.ret
  · show (0 : Int) ≤ 1 ∧ (1 : Int) < 3; decide
  · show (0 : Int) ≤ 2 ∧ (2 : Int) < 3; decide

end Sample

end Pia.Relax

#print axioms Pia.Relax.relax_verified
#print axioms Pia.Relax.relax_sound
#print axioms Pia.Relax.identity_relaxes
#print axioms Pia.Relax.relax_iff_demand
#print axioms Pia.Relax.post_entails_demand
#print axioms Pia.Relax.no_weakest
#print axioms Pia.Relax.functional_invisible
#print axioms Pia.Relax.Visible.is_instance
#print axioms Pia.Relax.relax_visible
#print axioms Pia.Relax.in_place_unsound
#print axioms Pia.Relax.stale_fact
#print axioms Pia.Relax.partial_clone_diverges
#print axioms Pia.Relax.diverging_clone_rejected
#print axioms Pia.Relax.boundary_complete
#print axioms Pia.Relax.oracle_sound
#print axioms Pia.Relax.oracle_verified
#print axioms Pia.Relax.unsound_oracle_breaks
#print axioms Pia.Relax.relax_any_choice
#print axioms Pia.Relax.Sample.sample_verified
#print axioms Pia.Relax.Sample.sample_differs
