; The C side of thinlto.pia: what `clang -flto=thin -c` makes of
;   uint32_t tri(uint16_t n);
;   uint32_t ten(void) { return tri(10); }
target triple = "x86_64-unknown-linux-gnu"

declare i32 @tri(i16 zeroext)

define i32 @ten() {
  %r = call i32 @tri(i16 zeroext 10)
  ret i32 %r
}
