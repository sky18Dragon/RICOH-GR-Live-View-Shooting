#pragma once

// Camera brand compiled into this firmware, chosen per build env in
// platformio.ini. A firmware drives exactly one brand; a plain build is Ricoh.
// Models within a brand have their own switches (e.g. RicohModelSelection.h).
#ifndef RVF_BRAND_RICOH
#define RVF_BRAND_RICOH 1
#endif
#ifndef RVF_BRAND_FUJIFILM
#define RVF_BRAND_FUJIFILM 0
#endif

#if (RVF_BRAND_RICOH != 0) + (RVF_BRAND_FUJIFILM != 0) != 1
#error "Enable exactly one camera brand (RVF_BRAND_RICOH / RVF_BRAND_FUJIFILM)"
#endif
