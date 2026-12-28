# Delegated for AzerothCore

An AzerothCore module that lets ordinary players do a few things that normally take a Game Master: change their race, faction, name or class, visit a friend, or travel to a fixed place. Each command has its own switch, and all are off by default.

## Usage

```
.changerace        // choose a new race at the character selection screen
.changefaction     // choose a new faction there
.changename        // choose a new name there
.changeclass mage  // be a mage from the next login on

.changerace cancel // each of the four can be withdrawn before you log out

.fast home         // go to the home town named in the config
.fast arena        // go to the arena named in the config

.appear Name       // go to a player, once per hour
.summon Name       // bring a player to you, once per hour

.delegated help        // list the commands that are switched on, with price and cooldown
.delegated reset Name  // for GMs: end the cooldowns of a player
```

## Changing class

You keep your level, gold, bags, professions, riding, mounts and companions. You lose the spells, talents, glyphs and unfinished quests of your old class, and a trainer teaches you the new spells. Worn gear the new class can not use is sent to your mailbox. A hunter's pets are kept in case you come back.

Only the classes your race can normally be are offered. Nobody can become a Death Knight, because they learn their basics in a story zone of their own.

## Install

Put the folder in `modules/`, re-run CMake and rebuild. There is no SQL to import and no client patch.

## Settings

Copy `conf/Delegated.conf.dist` to `Delegated.conf` and switch on what you want to offer. `.reload config` applies a change.

| Option | Default | |
|---|---|---|
| `Delegated.ChangeRace.Enable`, `.ChangeFaction.`, `.ChangeName.`, `.ChangeClass.` | `0` | `1` switches the command on. |
| `Delegated.ChangeRace.Cost`, `.ChangeFaction.`, `.ChangeName.`, `.ChangeClass.` | `0` | Price in copper: `10000` is 1 gold. |
| `Delegated.Appear.Enable`, `Delegated.Summon.Enable` | `0` | `1` switches the command on. |
| `Delegated.Appear.Cooldown`, `Delegated.Summon.Cooldown` | `3600` | Seconds before the same character can use it again. `0` is no wait. |
| `Delegated.FastHome.Enable`, `Delegated.FastArena.Enable` | `0` | `1` switches the command on. |
| `Delegated.FastHome.Place`, `Delegated.FastArena.Place` | `Dalaran`, `TheGreatArena` | Where they go: a name from the `game_tele` table. |

## Good to know

- Race, faction and name are paid when you ask for the change, and not refunded if you cancel. The class is paid when it changes.
- `.fast` does not work in combat, in flight or in a battleground.
- `.appear` and `.summon` are the GM commands themselves, so all their usual rules apply. Players can not use them on a GM account.
- The waits of `.appear` and `.summon` are separate. A try that fails does not count, and a server restart clears them.
- `.summon` does not ask the other player first.

## Credits

The `.fast` commands come from [mod-quick-teleport](https://github.com/azerothcore/mod-quick-teleport), made by [kraftmatic](https://github.com/kraftmatic) and its [contributors](https://github.com/azerothcore/mod-quick-teleport/graphs/contributors), which in turn thanks Talamortis.

## License

Released under the [GNU Affero General Public License v3.0](LICENSE) (AGPL-3.0), like most AzerothCore modules.

## External Links

- [AzerothCore](https://github.com/azerothcore/azerothcore-wotlk)
- [AzerothCore module guide](https://www.azerothcore.org/wiki/create-a-module)
