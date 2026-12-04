-- The Lean proofs of Pia.Wrap (ADR 0061): the ring laws of i32
-- wrapping arithmetic. `piac --emit=lean` translates each @overflow(wrap)
-- function as its exact value reduced by Int.bmod into i32's range, and
-- reducing modulo 2^32 is a ring homomorphism, so each law is the
-- integers' own law, carried through a congruence. pia_lean_proof checks
-- them against Wrap.pia and writes the receipts its pia_library is
-- proved with.

import Statements
import Mathlib.Tactic

namespace WrapProofs

/-- An i32's range, as the statements state it. -/
private abbrev R (x : Int) : Prop := -2147483648 ≤ x ∧ x ≤ 2147483647

/-- A reduced value is in i32's range. -/
private theorem bmod_range (v : Int) : R (Int.bmod v (2 ^ 32)) := by
  have h1 := Int.le_bmod (x := v) (m := 2 ^ 32) (by norm_num)
  have h2 := Int.bmod_lt (x := v) (m := 2 ^ 32) (by norm_num)
  norm_num at h1 h2 ⊢
  constructor <;> omega

/-- A reduced value is congruent to the value. -/
private theorem bmod_modeq (v : Int) : Int.bmod v (2 ^ 32) ≡ v [ZMOD 2 ^ 32] := by
  have h := Int.bmod_emod (x := v) (m := 2 ^ 32)
  push_cast at h
  exact h

/-- Congruent values reduce to the same i32. -/
private theorem bmod_ext {a b : Int} (h : a ≡ b [ZMOD 2 ^ 32]) :
    Int.bmod a (2 ^ 32) = Int.bmod b (2 ^ 32) := by
  have h' : a % ((2 ^ 32 : Nat) : Int) = b % ((2 ^ 32 : Nat) : Int) := by
    push_cast; exact h
  rw [← Int.emod_bmod, h', Int.emod_bmod]

/-- An i32 reduces to itself. -/
private theorem bmod_self {x : Int} (hx : R x) : Int.bmod x (2 ^ 32) = x := by
  have h := bmod_range x
  have e := bmod_modeq x
  unfold Int.ModEq at e
  norm_num at h e ⊢
  omega

private theorem wadd_eq {x y : Int} (hx : R x) (hy : R y) :
    Pia.Wrap.wadd x y = Int.bmod (x + y) (2 ^ 32) := by
  unfold Pia.Wrap.wadd
  split
  · rfl
  · rename_i h; exact absurd ⟨hx, hy⟩ h

private theorem wmul_eq {x y : Int} (hx : R x) (hy : R y) :
    Pia.Wrap.wmul x y = Int.bmod (x * y) (2 ^ 32) := by
  unfold Pia.Wrap.wmul
  split
  · rfl
  · rename_i h; exact absurd ⟨hx, hy⟩ h

private theorem wneg_eq {x : Int} (hx : R x) :
    Pia.Wrap.wneg x = Int.bmod (0 - x) (2 ^ 32) := by
  unfold Pia.Wrap.wneg
  split
  · rfl
  · rename_i h; exact absurd hx h

private theorem one_r : R 1 := by constructor <;> norm_num
private theorem zero_r : R 0 := by constructor <;> norm_num

theorem add_assoc : Pia.Wrap.add_assoc := by
  intro x y z ⟨hx, hy, hz⟩
  rw [wadd_eq hx hy, wadd_eq (bmod_range _) hz, wadd_eq hy hz,
    wadd_eq hx (bmod_range _)]
  apply bmod_ext
  calc Int.bmod (x + y) (2 ^ 32) + z ≡ (x + y) + z [ZMOD 2 ^ 32] :=
        (bmod_modeq _).add_right z
    _ = x + (y + z) := by ring
    _ ≡ x + Int.bmod (y + z) (2 ^ 32) [ZMOD 2 ^ 32] :=
        ((bmod_modeq _).symm).add_left x

theorem add_comm : Pia.Wrap.add_comm := by
  intro x y ⟨hx, hy⟩
  rw [wadd_eq hx hy, wadd_eq hy hx, _root_.add_comm x y]

theorem add_zero : Pia.Wrap.add_zero := by
  intro x hx
  rw [wadd_eq hx zero_r, _root_.add_zero, bmod_self hx]

theorem add_neg : Pia.Wrap.add_neg := by
  intro x hx
  rw [wneg_eq hx, wadd_eq hx (bmod_range _)]
  have h : Int.bmod (x + Int.bmod (0 - x) (2 ^ 32)) (2 ^ 32) = Int.bmod 0 (2 ^ 32) := by
    apply bmod_ext
    calc x + Int.bmod (0 - x) (2 ^ 32) ≡ x + (0 - x) [ZMOD 2 ^ 32] :=
          (bmod_modeq _).add_left x
      _ = 0 := by ring
  rw [h, bmod_self zero_r]

theorem mul_assoc : Pia.Wrap.mul_assoc := by
  intro x y z ⟨hx, hy, hz⟩
  rw [wmul_eq hx hy, wmul_eq (bmod_range _) hz, wmul_eq hy hz,
    wmul_eq hx (bmod_range _)]
  apply bmod_ext
  calc Int.bmod (x * y) (2 ^ 32) * z ≡ (x * y) * z [ZMOD 2 ^ 32] :=
        (bmod_modeq _).mul_right z
    _ = x * (y * z) := by ring
    _ ≡ x * Int.bmod (y * z) (2 ^ 32) [ZMOD 2 ^ 32] :=
        ((bmod_modeq _).symm).mul_left x

theorem mul_comm : Pia.Wrap.mul_comm := by
  intro x y ⟨hx, hy⟩
  rw [wmul_eq hx hy, wmul_eq hy hx, _root_.mul_comm x y]

theorem mul_one : Pia.Wrap.mul_one := by
  intro x hx
  rw [wmul_eq hx one_r, _root_.mul_one, bmod_self hx]

theorem distrib : Pia.Wrap.distrib := by
  intro x y z ⟨hx, hy, hz⟩
  rw [wadd_eq hy hz, wmul_eq hx (bmod_range _), wmul_eq hx hy, wmul_eq hx hz,
    wadd_eq (bmod_range _) (bmod_range _)]
  apply bmod_ext
  calc x * Int.bmod (y + z) (2 ^ 32) ≡ x * (y + z) [ZMOD 2 ^ 32] :=
        (bmod_modeq _).mul_left x
    _ = x * y + x * z := by ring
    _ ≡ Int.bmod (x * y) (2 ^ 32) + Int.bmod (x * z) (2 ^ 32) [ZMOD 2 ^ 32] :=
        ((bmod_modeq _).symm).add ((bmod_modeq _).symm)

end WrapProofs
