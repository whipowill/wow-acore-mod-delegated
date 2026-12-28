// Delegated: a few GM commands for ordinary players, each with its own switch in Delegated.conf.
//
//   .changerace  .changefaction  .changename      the GM commands `.character changerace / changefaction / rename`, for yourself (done at the character selection screen)
//   .changeclass <class>                          has no GM counterpart: done here, when you log out
//   .respawn  .appear  .summon  .tele             the GM commands themselves: the switch only lets players use them; all but respawn with a cooldown (see DelegatedAccess)
//   .delegated help                               lists the commands that are switched on, with their price and cooldown
//   .delegated reset [player]                     for GMs: that player's cooldowns are over
//   .fast home  .fast arena                       to a fixed place, named in the config (took the place of the module mod-quick-teleport)
#include "ModDelegated.h"
#include "AllCommandScript.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "CommandScript.h"
#include "Config.h"
#include "GameTime.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "PlayerScript.h"
#include "QuestDef.h"
#include "RBAC.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "StringConvert.h"
#include "Tokenize.h"
#include "Util.h"
#include "WorldSession.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

using namespace Acore::ChatCommands;

namespace
{
    using Args = Optional<std::vector<std::string_view>>;       // Optional: a plain vector would need at least one word

    struct ClassName { char const* word; uint8 id; char const* shown; };
    constexpr ClassName CLASS_NAMES[] =
    {
        { "warrior", CLASS_WARRIOR, "Warrior" }, { "paladin", CLASS_PALADIN, "Paladin" }, { "hunter", CLASS_HUNTER, "Hunter" }, { "rogue", CLASS_ROGUE, "Rogue" },
        { "priest", CLASS_PRIEST, "Priest" }, { "shaman", CLASS_SHAMAN, "Shaman" }, { "mage", CLASS_MAGE, "Mage" }, { "warlock", CLASS_WARLOCK, "Warlock" },
        { "druid", CLASS_DRUID, "Druid" }, { "deathknight", CLASS_DEATH_KNIGHT, "Death Knight" },
    };

    std::unordered_map<ObjectGuid, uint8> s_newClass;           // asked for, done at the next logout
    // the commands with a cooldown: the core's name (".tele" is short for its ".teleport"), what players type, the name in the config
    struct Limited { char const* core; char const* shown; char const* key; };
    constexpr Limited LIMITED[] = { { "appear", ".appear", "Appear" }, { "summon", ".summon", "Summon" }, { "teleport", ".tele", "Tele" } };
    constexpr std::size_t SUMMON = 1, TELE = 2;

    std::unordered_map<ObjectGuid, std::array<time_t, std::size(LIMITED)>> s_lastUse;   // when each last worked; kept over a logout, not over a server restart
    std::unordered_map<ObjectGuid, std::string> s_notDone;      // why it was not done, told at the next login

    bool Allowed(std::string const& name) { return sConfigMgr->GetOption<bool>("Delegated." + name + ".Enable", false); }
    uint32 Cost(std::string const& name) { return sConfigMgr->GetOption<uint32>("Delegated." + name + ".Cost", 0); }

    // all the words as one, in lower case: "Death Knight" = "deathknight"
    std::string Joined(Args const& args)
    {
        std::string out;
        if (args)
            for (std::string_view word : *args)
                out += word;
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return out;
    }

    char const* ShownClass(uint8 id)
    {
        for (ClassName const& c : CLASS_NAMES)
            if (c.id == id)
                return c.shown;
        return "?";
    }

    // Death knights start in a story zone of their own that teaches them their basics: nobody can become one half way.
    bool CanBecome(Player const* player, uint8 id)
    {
        return id != CLASS_DEATH_KNIGHT && id != player->getClass() && sObjectMgr->GetPlayerInfo(player->getRace(true), id);
    }

    // .changerace / .changefaction / .changename: set the "at login" flag, the core does the rest when the player confirms at the character selection screen.
    bool ChangeAtLogin(ChatHandler* handler, Args const& args, AtLoginFlags flag, char const* what, std::string const& key)
    {
        Player* player = handler->GetSession()->GetPlayer();
        std::string const cmd = std::string(".change") + what;
        if (!Allowed(key))
        {
            handler->PSendSysMessage("A {} change is not offered on this server.", what);
            return true;
        }
        std::string const word = Joined(args);
        if (word == "cancel")
        {
            if (!player->HasAtLoginFlag(flag))
            {
                handler->PSendSysMessage("You have no {} change waiting.", what);
                return true;
            }
            player->RemoveAtLoginFlag(flag, true);
            handler->PSendSysMessage("Your {} change was cancelled.", what);
            return true;
        }
        if (!word.empty())
        {
            handler->PSendSysMessage("Usage: {}   (offers the {} change at the character selection screen)   or   {} cancel", cmd, what, cmd);
            return true;
        }
        if (player->HasAtLoginFlag(flag))
        {
            handler->PSendSysMessage("Your {} change is already waiting: log out to the character selection screen. ({} cancel withdraws it.)", what, cmd);
            return true;
        }
        uint32 const cost = Cost(key);
        if (cost && !player->HasEnoughMoney(cost))
        {
            handler->PSendSysMessage("A {} change costs {} copper ({} gold).", what, cost, cost / GOLD);
            return true;
        }
        if (cost)
            player->ModifyMoney(-int32(cost));

        player->SetAtLoginFlag(flag);
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_UPD_ADD_AT_LOGIN_FLAG);   // kept even if the server stops before the next save
        stmt->SetData(0, uint16(flag));
        stmt->SetData(1, player->GetGUID().GetCounter());
        CharacterDatabase.Execute(stmt);

        handler->PSendSysMessage("Your {} change is ready. Log out to the character selection screen: the game offers the change there. {} cancel withdraws it.", what, cmd);
        if (cost)
            handler->PSendSysMessage("{} copper was charged; it is not refunded if you cancel.", cost);
        return true;
    }

    // Is this place closed to players? Listed by name or by map. Names are compared as they are in game_tele, so a short form does not get around it.
    bool ClosedPlace(GameTele const* tele)
    {
        std::string const names = sConfigMgr->GetOption<std::string>("Delegated.Tele.NotTo", "GMIsland Prison JailOfficial JailAlliance JailHorde");
        std::string const maps = sConfigMgr->GetOption<std::string>("Delegated.Tele.NotToMaps", "13 25 35 37 44 169");
        for (std::string_view name : Acore::Tokenize(names, ' ', false))
            if (StringEqualI(name, tele->name))
                return true;
        for (std::string_view map : Acore::Tokenize(maps, ' ', false))
            if (Acore::StringTo<uint32>(map) == tele->mapId)
                return true;
        return false;
    }

    // .fast home / .fast arena: the place is a name from the table game_tele, the one `.tele` uses
    bool GoFast(ChatHandler* handler, std::string const& key)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!Allowed(key))
        {
            handler->SendSysMessage("That journey is not offered on this server.");
            return true;
        }
        if (player->IsInCombat() || player->IsInFlight() || player->InBattleground())
        {
            handler->SendSysMessage(player->IsInCombat() ? "Not in combat." : player->IsInFlight() ? "Not while you are flying." : "Not from a battleground or an arena.");
            return true;
        }
        std::string const place = sConfigMgr->GetOption<std::string>("Delegated." + key + ".Place", key == "FastHome" ? "Dalaran" : "TheGreatArena");
        GameTele const* tele = sObjectMgr->GetGameTele(place, true);
        if (!tele)
        {
            LOG_ERROR("module", "Delegated: Delegated.{}.Place = \"{}\" is not a name in the table game_tele.", key, place);
            handler->SendSysMessage("That place could not be found.");
            return true;
        }
        player->TeleportTo(tele->mapId, tele->position_x, tele->position_y, tele->position_z, tele->orientation);
        return true;
    }

    // ---------------------------------------------------------------------------------------------------- the class change
    // Runs at logout, just before the core saves the character, so the core itself writes the result. The client only learns of a class at login.
    void RemovePets(Player* player)
    {
        Pet* pet = player->GetPet();
        player->RemovePet(pet, pet && pet->getPetType() == SUMMON_PET ? PET_SAVE_AS_DELETED : PET_SAVE_NOT_IN_SLOT);
        player->SetTemporaryUnsummonedPetNumber(0);
        player->SetLastPetSpell(0);
        // Demons and the like go (they can be summoned anew), or a hunter's "Call Pet" could find one of them later. A hunter's beasts are kept for a way back.
        if (PetStable* stable = player->GetPetStable())
            std::erase_if(stable->UnslottedPets, [](PetStable::PetInfo const& info)
            {
                if (info.Type != SUMMON_PET)
                    return false;
                Pet::DeleteFromDB(info.PetNumber);
                return true;
            });
    }

    void RemoveTalentsAndGlyphs(Player* player)
    {
        player->resetTalents(true);                             // the active set
        std::vector<uint32> rest;                               // and the other one
        for (auto const& [spell, talent] : player->GetTalentMap())
            if (talent->State != PLAYERSPELL_REMOVED)
                rest.push_back(spell);
        for (uint32 spell : rest)
        {
            player->_removeTalentAurasAndSpells(spell);
            player->removeSpell(spell, SPEC_MASK_ALL, false);
            player->_removeTalent(spell, SPEC_MASK_ALL);
        }

        for (uint8 slot = 0; slot < MAX_GLYPH_SLOT_INDEX; ++slot)
            if (GlyphPropertiesEntry const* glyph = sGlyphPropertiesStore.LookupEntry(player->GetGlyph(slot)))
                player->RemoveAurasDueToSpell(glyph->SpellId);
        uint8 const active = player->GetActiveSpec();
        for (uint8 spec = 0; spec < player->GetSpecsCount(); ++spec)
        {
            player->SetActiveSpec(spec);
            for (uint8 slot = 0; slot < MAX_GLYPH_SLOT_INDEX; ++slot)
                player->SetGlyph(slot, 0, true);
            if (spec != active)
                CharacterDatabase.Execute("DELETE FROM character_action WHERE guid = {} AND spec = {}", player->GetGUID().GetCounter(), spec);
        }
        player->SetActiveSpec(active);
    }

    void RemoveClassQuests(Player* player)
    {
        for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 const id = player->GetQuestSlotQuestId(slot);
            Quest const* quest = id ? sObjectMgr->GetQuestTemplate(id) : nullptr;
            if (!quest || !quest->GetRequiredClasses() || (quest->GetRequiredClasses() & player->getClassMask()))
                continue;
            if (quest->HasSpecialFlag(QUEST_SPECIAL_FLAGS_TIMED))
                player->RemoveTimedQuest(id);
            player->TakeQuestSourceItem(id, false);
            player->AbandonQuest(id);
            player->RemoveActiveQuest(id);
            player->SetQuestSlot(slot, 0);
        }
    }

    void ChangeClass(Player* player, uint8 newClass)
    {
        uint8 const race = player->getRace(true), oldClass = player->getClass();
        ChrClassesEntry const* oldEntry = sChrClassesStore.LookupEntry(oldClass);
        uint32 const oldFamily = oldEntry ? oldEntry->spellfamily : 0;

        player->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
        player->UnsummonAllTotems();
        RemovePets(player);
        RemoveTalentsAndGlyphs(player);

        player->SetByteValue(UNIT_FIELD_BYTES_0, 1, newClass);
        player->InitRunes();

        // what the new class can not have goes; professions, riding, mounts, pets and languages stay
        for (uint32 id = 0; id < sSkillLineStore.GetNumRows(); ++id)
            if (sSkillLineStore.LookupEntry(id) && player->HasSkill(id) && !GetSkillRaceClassInfo(id, race, newClass))
                player->SetSkill(uint16(id), 0, 0, 0);
        std::vector<uint32> gone;
        for (auto const& [spell, known] : player->GetSpellMap())
            if (known->State != PLAYERSPELL_REMOVED)
                if (SpellInfo const* info = sSpellMgr->GetSpellInfo(spell); !player->IsSpellFitByClassAndRace(spell) || (info && oldFamily && info->SpellFamilyName == oldFamily))
                    gone.push_back(spell);
        for (uint32 spell : gone)
            player->removeSpell(spell, SPEC_MASK_ALL, false);

        RemoveClassQuests(player);
        player->SetUInt32Value(PLAYER_AMMO_ID, 0);

        // what a new character of that class starts with
        player->LearnDefaultSkills();
        player->LearnCustomSpells();
        RewardedQuestSet const rewarded = player->getRewardedQuests();
        for (uint32 id : rewarded)                              // somebody who comes back to a class: the spells from its quests
            if (Quest const* quest = sObjectMgr->GetQuestTemplate(id); quest && (quest->GetRequiredClasses() & player->getClassMask()))
                player->learnQuestRewardedSpells(quest);
        for (uint8 button = 0; button < MAX_ACTION_BUTTONS; ++button)
            player->removeActionButton(button);
        if (PlayerInfo const* info = sObjectMgr->GetPlayerInfo(race, newClass))
            for (PlayerCreateInfoAction const& action : info->action)
                player->addActionButton(action.button, action.action, action.type);
        player->InitTalentForLevel();

        // The core has no call for this one (names in chat and lists are colored by it until the next restart)
        if (CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(player->GetGUID()))
            const_cast<CharacterCacheEntry*>(entry)->Class = newClass;

        LOG_INFO("module", "Delegated: {} ({}) changed class from {} to {}.", player->GetName(), player->GetGUID().ToString(), ShownClass(oldClass), ShownClass(newClass));
    }
}

class DelegatedCommand : public CommandScript
{
public:
    DelegatedCommand() : CommandScript("DelegatedCommand") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable fastTable =
        {
            { "home",  HandleFastHome,  SEC_PLAYER, Console::No },
            { "arena", HandleFastArena, SEC_PLAYER, Console::No },
        };
        static ChatCommandTable delegatedTable =
        {
            { "",      HandleHelp,  SEC_PLAYER,     Console::Yes },
            { "help",  HandleHelp,  SEC_PLAYER,     Console::Yes },
            { "reset", HandleReset, SEC_GAMEMASTER, Console::Yes },
        };
        static ChatCommandTable commandTable =
        {
            { "delegated", delegatedTable },
            { "fast", fastTable },
            { "changerace",    HandleChangeRace,    SEC_PLAYER, Console::No },
            { "changefaction", HandleChangeFaction, SEC_PLAYER, Console::No },
            { "changename",    HandleChangeName,    SEC_PLAYER, Console::No },
            { "changeclass",   HandleChangeClass,   SEC_PLAYER, Console::No },
        };
        return commandTable;
    }

    // Only what is switched on, so nobody is told about a command that then refuses.
    static bool HandleHelp(ChatHandler* handler)
    {
        struct Line { char const* key; char const* text; };
        constexpr Line LINES[] =
        {
            { "ChangeRace",    ".changerace - choose a new race at the character selection screen" },
            { "ChangeFaction", ".changefaction - choose a new faction there" },
            { "ChangeName",    ".changename - choose a new name there" },
            { "ChangeClass",   ".changeclass <class> - be another class from your next login on" },
            { "FastHome",      ".fast home - travel to the home town" },
            { "FastArena",     ".fast arena - travel to the arena" },
            { "Respawn",       ".respawn - bring the selected dead creature back" },
            { "Appear",        ".appear <player> - go to a player" },
            { "Summon",        ".summon <player> - bring a player to you" },
            { "Tele",          ".tele <place> - go to a place by name" },
        };

        WorldSession const* session = handler->GetSession();
        bool const gm = !session || session->GetSecurity() > SEC_PLAYER;            // no cooldowns for them
        auto const used = session && session->GetPlayer() ? s_lastUse.find(session->GetPlayer()->GetGUID()) : s_lastUse.end();
        time_t const now = GameTime::GetGameTime().count();
        bool any = false, change = false;
        for (Line const& line : LINES)
        {
            std::string const key = line.key;
            if (!Allowed(key))
                continue;
            if (!any)
                handler->SendSysMessage("Commands you can use:");
            any = true;

            std::string text = line.text;
            if (key.starts_with("Change"))
            {
                change = true;
                if (uint32 const cost = Cost(key))
                    text += cost % GOLD ? Acore::StringFormat(" (costs {} copper)", cost) : Acore::StringFormat(" (costs {} gold)", cost / GOLD);
            }
            for (std::size_t i = 0; i < std::size(LIMITED) && !gm; ++i)
                if (key == LIMITED[i].key)
                    if (uint32 const wait = sConfigMgr->GetOption<uint32>("Delegated." + key + ".Cooldown", 3600))
                    {
                        time_t const ready = used != s_lastUse.end() ? used->second[i] + time_t(wait) : 0;
                        text += now < ready ? Acore::StringFormat(" (ready in {})", secsToTimeString(ready - now)) : Acore::StringFormat(" (once every {}, ready now)", secsToTimeString(wait));
                    }
            handler->SendSysMessage(text);
        }
        if (!any)
            handler->SendSysMessage("No player commands are switched on here.");
        if (change)
            handler->SendSysMessage("Changed your mind? Add the word cancel before you log out, for example: .changename cancel");
        if (gm)
            handler->SendSysMessage("For Game Masters: .delegated reset <player> - end that player's cooldowns");
        return true;
    }

    // a name (also of somebody offline), or else the selected player
    static bool HandleReset(ChatHandler* handler, Optional<PlayerIdentifier> who)
    {
        if (!who)
            who = PlayerIdentifier::FromTargetOrSelf(handler);
        if (!who)
        {
            handler->SendErrorMessage("Usage: .delegated reset <player>   (or select the player first)");
            return false;
        }
        if (!s_lastUse.erase(who->GetGUID()))
        {
            handler->PSendSysMessage("{} has no cooldown running.", who->GetName());
            return true;
        }
        handler->PSendSysMessage("{} can use .appear, .summon and .tele again right away.", who->GetName());
        if (Player* player = who->GetConnectedPlayer(); player && (!handler->GetSession() || handler->GetSession()->GetPlayer() != player))
            ChatHandler(player->GetSession()).SendSysMessage("A Game Master has reset your cooldowns: you can use the travel commands again.");
        return true;
    }

    static bool HandleFastHome(ChatHandler* handler) { return GoFast(handler, "FastHome"); }
    static bool HandleFastArena(ChatHandler* handler) { return GoFast(handler, "FastArena"); }
    static bool HandleChangeRace(ChatHandler* handler, Args args) { return ChangeAtLogin(handler, args, AT_LOGIN_CHANGE_RACE, "race", "ChangeRace"); }
    static bool HandleChangeFaction(ChatHandler* handler, Args args) { return ChangeAtLogin(handler, args, AT_LOGIN_CHANGE_FACTION, "faction", "ChangeFaction"); }
    static bool HandleChangeName(ChatHandler* handler, Args args) { return ChangeAtLogin(handler, args, AT_LOGIN_RENAME, "name", "ChangeName"); }

    static bool HandleChangeClass(ChatHandler* handler, Args args)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!Allowed("ChangeClass"))
        {
            handler->SendSysMessage("A class change is not offered on this server.");
            return true;
        }
        std::string const word = Joined(args);
        if (word == "cancel")
        {
            handler->SendSysMessage(s_newClass.erase(player->GetGUID()) ? "Your class change was cancelled." : "You have no class change waiting.");
            return true;
        }
        auto const itr = std::find_if(std::begin(CLASS_NAMES), std::end(CLASS_NAMES), [&](ClassName const& c) { return word == c.word; });
        if (itr == std::end(CLASS_NAMES) || !CanBecome(player, itr->id))
        {
            std::string can;
            for (ClassName const& c : CLASS_NAMES)
                if (CanBecome(player, c.id))
                    can += (can.empty() ? "" : ", ") + std::string(c.word);
            handler->PSendSysMessage("Usage: .changeclass <class>   or   .changeclass cancel. Your race can become: {}.", can);
            return true;
        }
        uint32 const cost = Cost("ChangeClass");
        if (cost && !player->HasEnoughMoney(cost))
        {
            handler->PSendSysMessage("A class change costs {} copper ({} gold).", cost, cost / GOLD);
            return true;
        }
        s_newClass[player->GetGUID()] = itr->id;
        handler->PSendSysMessage("You will be a {} the next time you log in. Log out to make it so, or type .changeclass cancel.", itr->shown);
        handler->SendSysMessage("You lose all spells, talents and glyphs of your class; a trainer teaches the new ones. You keep your level, professions, mounts and bags. "
            "Worn gear the new class can not use is sent to your mailbox.");
        if (cost)
            handler->PSendSysMessage("It costs {} copper, taken when you log out.", cost);
        return true;
    }
};

class DelegatedPlayer : public PlayerScript
{
public:
    DelegatedPlayer() : PlayerScript("DelegatedPlayer", { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_BEFORE_LOGOUT }) { }

    void OnPlayerBeforeLogout(Player* player) override
    {
        auto const itr = s_newClass.find(player->GetGUID());
        if (itr == s_newClass.end())
            return;
        uint8 const newClass = itr->second;
        s_newClass.erase(itr);

        uint32 const cost = Cost("ChangeClass");
        char const* why = !Allowed("ChangeClass") ? "it is switched off now" : !CanBecome(player, newClass) ? "your race can not be that class" :
            !player->IsAlive() ? "you were dead when you logged out" : player->InBattleground() ? "you were in a battleground or an arena" :
            cost && !player->HasEnoughMoney(cost) ? "you did not have the money any more" : nullptr;
        if (why)
        {
            s_notDone[player->GetGUID()] = why;
            return;
        }
        if (cost)
            player->ModifyMoney(-int32(cost));
        ChangeClass(player, newClass);
    }

    void OnPlayerLogin(Player* player) override
    {
        auto const itr = s_notDone.find(player->GetGUID());
        if (itr == s_notDone.end())
            return;
        ChatHandler(player->GetSession()).PSendSysMessage("Your class was not changed: {}. Type .changeclass again to try once more.", itr->second);
        s_notDone.erase(itr);
    }
};

// .respawn / .appear / .summon / .tele stay the core's own commands, checks included. The core asks this hook whether somebody may see and use a command: false = yes, whatever the rank.
class DelegatedAccess : public AllCommandScript
{
public:
    DelegatedAccess() : AllCommandScript("DelegatedAccess", { ALLCOMMANDHOOK_ON_TRY_EXECUTE_COMMAND, ALLCOMMANDHOOK_ON_BEFORE_IS_INVOKER_VISIBLE }) { }

    // The cooldown of .appear, .summon and .tele, players only. The command is run from here, so that one that fails (wrong name, not allowed there) does not count.
    bool OnTryExecuteCommand(ChatHandler& handler, std::string_view cmdStr) override
    {
        if (_running || handler.IsConsole() || handler.GetSession()->GetSecurity() > SEC_PLAYER || !handler.GetSession()->GetPlayer())
            return true;

        // which command is it? The core also takes short forms (".app Name"), so let it work out the full name
        std::string_view const word = cmdStr.substr(0, cmdStr.find(' '));
        std::vector<std::string> const full = Acore::ChatCommands::GetAutoCompletionsFor(handler, std::string(word) + " x");
        if (full.size() != 1)
            return true;
        auto const itr = std::find_if(std::begin(LIMITED), std::end(LIMITED), [&](Limited const& l) { return full[0] == std::string(l.core) + " x"; });
        if (itr == std::end(LIMITED))
            return true;
        std::size_t const which = itr - std::begin(LIMITED);

        Player* player = handler.GetSession()->GetPlayer();
        std::string_view rest = cmdStr.substr(word.size());     // what follows the command: read the way the command itself does it, links in chat too
        rest.remove_prefix(std::min(rest.find_first_not_of(' '), rest.size()));
        if (which == TELE)
        {
            GameTele const* tele = nullptr;
            if (!rest.empty() && Acore::Impl::ChatCommands::ArgInfo<GameTele const*>::TryConsume(tele, &handler, rest) && tele && ClosedPlace(tele))
            {
                handler.SendSysMessage("That place is closed to travelers.");
                return false;
            }
        }

        uint32 const wait = sConfigMgr->GetOption<uint32>(std::string("Delegated.") + itr->key + ".Cooldown", 3600);
        if (!wait)
            return true;

        ObjectGuid const guid = player->GetGUID();
        time_t const now = GameTime::GetGameTime().count();
        if (auto const used = s_lastUse.find(guid); used != s_lastUse.end() && now < used->second[which] + time_t(wait))
        {
            handler.PSendSysMessage("You can use {} again in {}.", itr->shown, secsToTimeString(used->second[which] + wait - now));
            return false;
        }

        ObjectGuid traveler = guid;                             // who should be on the way afterwards
        if (which == SUMMON)
        {
            PlayerIdentifier named;
            if (rest.empty())
            {
                Optional<PlayerIdentifier> const selected = PlayerIdentifier::FromTarget(&handler);
                traveler = selected ? selected->GetGUID() : ObjectGuid::Empty;
            }
            else
                traveler = Acore::Impl::ChatCommands::ArgInfo<PlayerIdentifier>::TryConsume(named, &handler, rest) ? named.GetGUID() : ObjectGuid::Empty;
        }

        handler.SetSentErrorMessage(true);                      // the core clears it when it runs the command and sets it again when that fails
        _running = true;
        Acore::ChatCommands::TryExecuteCommand(handler, cmdStr);
        _running = false;
        // The commands do not notice when the journey itself is refused (a disabled dungeon, say): then nobody is on the way. Somebody offline is just moved.
        Player* moved = ObjectAccessor::FindConnectedPlayer(traveler);
        if (!handler.HasSentErrorMessage() && (moved ? moved->IsBeingTeleported() : which == SUMMON))
            s_lastUse[guid][which] = now;                       // a new entry starts at 0 for the others
        return false;                                           // done already
    }

    // By name, not by permission: the core replaces the permission with the rank in the world table `command`, if the command is listed there.
    // Only `.tele <place>` itself is "teleport": add, del, name and group have longer names.
    bool OnBeforeIsInvokerVisible(std::string name, Acore::Impl::ChatCommands::CommandPermissions /*permissions*/, ChatHandler const& who) override
    {
        if (who.IsConsole())
            return true;
        if (name == "respawn")
            return !Allowed("Respawn");
        for (Limited const& l : LIMITED)
            if (name == l.core)
                return !Allowed(l.key);
        return true;
    }

private:
    bool _running = false;
};

void AddDelegatedScripts()
{
    new DelegatedCommand();
    new DelegatedPlayer();
    new DelegatedAccess();
}
