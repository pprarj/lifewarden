# Lifewarden

A healer mod for Skyrim Special Edition. Heal, shield and raise the ally you
selected on the Shieldmates group board, without locking the camera on them.
Lifewarden adds nine hand spells, a shadow school that hurts enemies, and a
talent tree that grows as you heal and fight.

The spells are cast from either hand. The healing and shield spells act on the
ally selected on the board, or on you when nobody is selected or in reach. The
three shadow spells go to the enemy you aim at.

## The nine spells

| Level | Spell | What it does |
|---|---|---|
| Apprentice | Mara's Touch | Heals with a touch. |
| Apprentice | Renewal | Heals over time. Up to three allies can carry it at once. |
| Apprentice | Shadow Blade | Shadow damage to an enemy. |
| Adept | Aegis of Stendarr | A shield of borrowed health that soaks blows for a while. |
| Adept | Kynareth's Thread | A thread of life leaps to the hurt allies nearby, healing each a little less than the last. |
| Adept | Wither | Shadow damage over time. |
| Expert | Mercy of Arkay | Raises a fallen ally on the spot. |
| Expert | Mara's Blessing | A circle of light that heals every ally standing in it, you included. |
| Expert | Shadow Embrace | Shadow damage that comes back as healing: half of it by default, to the selected ally or to you. |

Each spell is learned from a spell tome named `Spell Tome: <spell>`.

## Where the tomes are sold

| Level | Base price | Sold by |
|---|---|---|
| Apprentice | 90 | Court wizards, Madena in Dawnstar and Colette Marence at the College of Winterhold |
| Adept | 320 | Madena and Colette Marence; also found as loot |
| Expert | 660 | Colette Marence; also found as loot |

Prices are the base price. Adept and Expert tomes only appear in a vendor's
stock once your Restoration reaches 40 and 65 respectively.

The plugin adds the nine tomes to the base game's Restoration tome lists
every time the game starts, so no vanilla record is overwritten and nothing
is written to your save. A tome shows up in a vendor's chest the next time it
restocks.

## Talents

Raising Restoration earns talent points. The talent tree has three branches,
Cure, Oath and Shadow, 26 talents in all, and runs on the Lodestone talent
panel. The panel opens from a key you choose in the mod menu, alone or held
with Shift, Ctrl or Alt, or from a button in the same menu. The panel does not
open in combat. With Intelligence Matters installed, permanent Intelligence adds
points too.

The tree is an optional package, `Lifewarden - Talents`, and the spells work
without it: every number stays at the one of the plugin, the talents and their
key leave the mod menu, and putting the package back brings a save's talents
back as they were.

## Requirements

- Shieldmates
- Lodestone
- SKSE
- Address Library for SKSE Plugins
- SkyUI
- Magelight UI or Prisma UI, to draw the talent panel

Optional: Intelligence Matters.

## License

Lifewarden is released under the GNU General Public License v3.0 (GPL-3.0).
See [LICENSE](LICENSE).

The DLL links [CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR), which
is GPL-3.0-or-later with its own exceptions; the exact version is the submodule
under `plugin-skse/extern/`.

## What is in this repository, and what is not

```
Scripts/Source/     Papyrus source (.psc)
plugin-skse/        SKSE plugin source (C++)
```

**This repository holds the source of what players receive.** The development
records and the development tools live in a separate private repository, on
purpose.

## Building

See [DEVELOPMENT.md](DEVELOPMENT.md).

## Contributing

Issues and patches are welcome. Because the development history lives
elsewhere, a pull request is judged on the code alone - explain the why in the
description rather than assuming shared context.
