#!/bin/sh
# Downloads Karpathy's tinyllamas checkpoints and converts them to safetensors
# using tools/llm/export.py (ADR 0067). Files are not checked in.
#
# Licences:
# - stories260K.bin and tok512.bin (karpathy/tinyllamas): MIT Licence.
# - stories15M.bin (karpathy/tinyllamas): MIT Licence.
# - tokenizer.bin for stories15M (32000-token SentencePiece vocabulary from
#   llama2.c): derived from Meta's Llama 2 tokenizer, subject to the Llama 2
#   Community License (https://ai.meta.com/llama/license/).
#
# Usage:
#   examples/llm/fetch_stories.sh [dir] [--15m]
#   bazel run //examples/llm:stories -- dir/stories260K.safetensors dir/tok512.bin
set -eu

dir="."
want_15m=0
for arg in "$@"; do
  case "$arg" in
    --15m) want_15m=1 ;;
    *) dir="$arg" ;;
  esac
done

repo_root="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$dir"
cd "$dir"

fetch() {
  url="$1"
  out="$2"
  if [ ! -f "$out" ]; then
    curl -sSfL --retry 3 -o "$out.part" "$url"
    mv "$out.part" "$out"
  fi
}

# stories260K (dim=64, hidden=172, layers=5, heads=8, kv_heads=4, vocab=512, seq=512)
fetch "https://huggingface.co/karpathy/tinyllamas/resolve/main/stories260K/stories260K.bin" stories260K.bin
fetch "https://huggingface.co/karpathy/tinyllamas/resolve/main/stories260K/tok512.bin" tok512.bin
python3 "$repo_root/tools/llm/export.py" stories260K.bin stories260K.safetensors
echo "$(pwd)/stories260K.safetensors"
echo "$(pwd)/tok512.bin"

if [ "$want_15m" -eq 1 ]; then
  # stories15M (dim=288, hidden=768, layers=6, heads=6, kv_heads=6, vocab=32000, seq=256)
  fetch "https://huggingface.co/karpathy/tinyllamas/resolve/main/stories15M.bin" stories15M.bin
  fetch "https://raw.githubusercontent.com/karpathy/llama2.c/master/tokenizer.bin" tokenizer.bin
  python3 "$repo_root/tools/llm/export.py" stories15M.bin stories15M.safetensors
  echo "$(pwd)/stories15M.safetensors"
  echo "$(pwd)/tokenizer.bin"
fi
