# Fonts

- `ui_font.vlw`: Noto Sans Bold at 15 px, the smooth font for the S.
- `ui_font_l.vlw`: the same font at 23 px (1.5x) for the L, so its larger
  screen draws text at the font's own size instead of scaling the small one
  up. Made with `tools/make_vlw.py` from Noto Sans Bold, with the same
  characters as `ui_font.vlw`.

Noto Sans is licensed under the SIL Open Font License 1.1.

# Flags

- `icao_countries.csv`: the ICAO 24-bit address blocks allocated to each
  country (ICAO Annex 10 Vol III, Chapter 9 appendix), with ISO codes.
- `flags_s.bin` / `flags_l.bin`: country flags as RGB332 pixels (24x16 for
  the S, 36x24 for the L), made by `tools/make_flags.py` from the
  [country-flag-icons](https://www.npmjs.com/package/country-flag-icons)
  SVGs (MIT licence). The same script writes `src/ui/country_flags_data.cpp`.
