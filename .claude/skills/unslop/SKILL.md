---
name: unslop
description: "Cut AI writing tells from Eglantine docs, ADRs, PR descriptions, commit messages, issue reports, and skill prose. Preserves technical meaning and exact symbol names."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Unslop

Edit prose to remove AI patterns while preserving technical meaning, exact
symbols, file names, commands, and tone. Apply to ADRs, docs, commit messages,
PR descriptions, issue bodies, and skill text.

## Rules

- Drop filler: "in order to" becomes "to"; cut "it is important to note that",
  "essentially", "basically", "simply", and "very". Use one hedge at most.
- Prefer plain words: "use" over "utilize" or "leverage"; "help" over
  "facilitate". Say what a mechanism does or give the number instead of how it
  feels.
- Remove AI vocabulary: additionally, crucial, delve, enhance, foster,
  landscape, pivotal, showcase, testament, underscore, vibrant.
- Use "is" or "has" instead of "serves as", "stands as", "boasts", or
  "features". Use active voice and name the actor.
- No "not just X, but Y". State the point directly. Do not force ideas into
  threes or use "from X to Y" unless both ends are on a real scale.
- One name per thing. Repeat it instead of cycling synonyms. Repeat articles
  and verbs instead of dropping them for speed.
- Use periods or commas instead of em dashes, en dashes, dash-hyphens, or
  parenthetical dashes. A colon introduces a list or example, never a loose
  connection.
- Do not bold every proper noun or acronym. Do not use bold-label-colon lines
  that restate their content. Use sentence-case headings.
- No decorative emojis, generic praise, agreement openers, or chatbot phrases.
  Straight quotes only.
- No metaphors, aphorisms, personified code, or figurative verbs where a
  literal phrase exists. Name the actual mechanism or effect.
- Split sentences that carry two thoughts. Readers should not need to reread a
  sentence. Vague attribution ("experts believe") is replaced by a named source
  or deleted.
- Cut generic conclusions. End on a concrete fact, plan, command, or open item.

## Review pass

Read the text once for meaning, then rewrite only the sentences that break
these rules. Keep exact flags, paths, identifiers, and quoted errors unchanged.
Check that no claim became vaguer or stronger than the source.
