// TermoMade — radio key shared by the base and every node (protocol v2, docs/06).
// Set TM_NET_KEY in include/secrets.h (git-ignored) and build the base AND the nodes with it:
// frames signed with another key are ignored, so a node built without it will not pair.
#pragma once
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#include "tm_protocol.h"

#ifndef TM_NET_KEY
#define TM_NET_KEY "termomade-default-radio-key"   // public: anyone can forge frames, see secrets.h.example
#define TM_NET_KEY_IS_DEFAULT 1
#endif

inline const tmp::Key& netKey() {
    static const tmp::Key k = tmp::keyFromPassphrase(TM_NET_KEY);
    return k;
}
