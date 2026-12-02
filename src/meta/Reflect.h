// Theory and concept reflection for metaprograms (ADR 0093, step 4): the
// builtins a generator reads a theory's sorts, spec functions, axioms and
// models through, and a concept's requirements and laws. docs/meta.md
// lists them.

#ifndef PIA_META_REFLECT_H
#define PIA_META_REFLECT_H

#include <optional>
#include <string>
#include <vector>

#include "meta/Interpreter.h"

namespace pia::meta {

// Whether `name` is one of the builtins `reflect` answers.
bool isReflectBuiltin(const std::string &name);

// Calls the reflection builtin `name` on `args`. `listing` is the
// program's items as the current pass found them, where a theory's
// models and a concept's item are looked up.
ValuePtr reflect(const std::string &name, const std::vector<ValuePtr> &args,
                 const std::vector<const syntax::Node *> &listing,
                 syntax::SourceLoc site);

// The name a node binds or refers to, or nothing for a node that has
// none: an item, a theory, a model, a sort, a parameter, an arrow type's
// named domain, a signature's member, a name or a type's name.
std::optional<std::string> nodeName(const syntax::Node &n);

} // namespace pia::meta

#endif // PIA_META_REFLECT_H
