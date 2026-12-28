# Delegated for AzerothCore

An AzerothCore module that gives ordinary players a few GM commands. Each one has its own switch, and all are off by default.

## Usage

```
.changerace        // choose a new race at the character selection screen
.changefaction     // choose a new faction there
.changename        // choose a new name there
.changeclass mage  // be a mage from the next login on

.changerace cancel // each of the four can be withdrawn before you log out

.fast home         // go to the home town named in the config
.fast arena        // go to the arena named in the config

.respawn           // bring the selected dead creature back
.appear Name       // go to a player
.summon Name       // bring a player to you
.tele Place        // go to any place the game has a name for

.delegated help        // list the commands that are switched on
.delegated reset Name  // for GMs: end the cooldowns of a player
```

## Changing class

You keep your level, gold, bags, professions, riding, mounts and companions. You lose the spells, talents, glyphs and unfinished quests of your old class, and a trainer teaches you the new spells. Worn gear the new class can not use is sent to your mailbox. A hunter's pets are kept in case you come back.

Only the classes your race can normally be are offered. Nobody can become a Death Knight, because they learn their basics in a story zone of their own.

## Notes

- `.fast` does not work in combat, in flight or in a battleground. The two places are names from the `game_tele` table, the same ones `.tele` knows.
- `.respawn`, `.appear`, `.summon` and `.tele` are the GM commands themselves, so all their usual rules apply. Players can not use them on a GM account.
- `.appear`, `.summon` and `.tele` can each be used once per hour by a character. The wait can be changed in the config, and a try that fails does not count.
- `.tele` does not take players to GM Island, the jails and unfinished maps. Both lists are in the config.
- `.summon` does not ask the other player first.

## License

Released under the [GNU Affero General Public License v3.0](LICENSE) (AGPL-3.0), like most AzerothCore modules.
