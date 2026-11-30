# ADR 0013 — ID-Based Localization and Independent Regional Formatting

## Status

Accepted for Phase 5G.

## Context

Genycaster's first UI checkpoint was English-first and most QML copy used
source-string translation calls. Expanding into search, discovery, Mini Apps,
messaging and other product surfaces before establishing a localization
contract would multiply hard-coded language and direction assumptions.

Language is also not the same concept as locale. A user may want Persian UI
copy while keeping a non-Iranian regional number/date convention, or English UI
copy with Iranian/Jalali date presentation. Token/FX valuation is another
independent concern and must not become implicit localization behavior.

## Decision

- Product-owned UI copy uses stable ID-based `qsTrId`/`qtTrId` catalogs.
- English is an explicit catalog and Persian is the first additional complete
  catalog.
- Runtime language changes install a `QTranslator` and call
  `QQmlEngine::retranslate()`.
- UI language controls global layout direction.
- Regional locale independently controls number/date/currency formatting.
- Calendar, timestamp display policy and time-zone are independent device-local preferences.
- Shahanshahi formatting uses Jalali calendar parts plus the historical +1180
  era offset (for example 1405 SH = 2585 Shahanshahi).
- Canonical timestamps and monetary values remain unformatted outside the
  presentation boundary.
- The existing currency preference remains the primary display unit; optional
  secondary display units can coexist without globally replacing it.
- IRR is canonical fiat identity; IRT/toman is an exact presentation denomination.
- Currency formatting does not perform FX or token-price conversion.
- Market valuation uses a provider-neutral quote contract with decimal text,
  timestamp and provenance; QML/localization never owns market fetching.
- User-generated text is never translated and gets content-sensitive direction.
- Localization preferences persist in QSettings, not the canonical SQLite
  domain store.
- No OS-specific localization implementation is introduced unless a future
  platform genuinely requires an adapter.

## Consequences

- Translation coverage can fail CI before untranslated UI proliferates.
- Persian can be a first-class RTL interface without forking screens.
- Regional formatting remains useful even for system languages that do not yet
  have a Genycaster UI catalog.
- New languages add catalogs rather than conditional QML branches.
- New calendars can extend the presentation formatter without changing protocol
  or provider models.
- Market-data/FX work remains independently testable derived infrastructure
  with source provenance and staleness semantics.
- Windows/Linux/macOS/mobile all use the same localization contract; platform
  acceptance is evidence, not architecture.


## Background notification localization

Independent receivers cannot assume that Qt/QML is running. The WNS native
receiver shares the generated JSON resource; APNs uses generated native
Localizable.strings resources with fixed alert keys and OS app-language
selection. Their localized
copy is projected from the reviewed UI TS catalogs by
ci/generate_notification_catalog.py: generated Android XML resources, an
embedded desktop companion JSON resource, and an embedded classic service
worker catalog. No translated platform source files are checked in.
Missing or unfinished notification translations fail generation. The main
application publishes only the selected language tag on startup and locale
changes; each receiver resolves the system choice at display time and falls
back to the English catalog for unsupported languages. Device language
preferences are independent of account bindings and survive sign-out.
User-generated actor names and cast text are not translated.
