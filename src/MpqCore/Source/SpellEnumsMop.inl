// The client-side constants of Wow-64.exe 5.4.8 (18414); a value without a known name is <SET>_<value>.
// SpellAttr11..13 have no names.
namespace mpq
{
    namespace
    {
        constexpr EnumEntry kMopEffects[] = {
            { 1, "INSTAKILL" }, { 2, "SCHOOL_DAMAGE" }, { 3, "DUMMY" }, { 4, "PORTAL_TELEPORT" }, { 5, "TELEPORT_UNITS" }, { 6, "APPLY_AURA" },
            { 7, "ENVIRONMENTAL_DAMAGE" }, { 8, "POWER_DRAIN" }, { 9, "HEALTH_LEECH" }, { 10, "HEAL" }, { 11, "BIND" }, { 12, "PORTAL" },
            { 13, "RITUAL_BASE" }, { 14, "RITUAL_SPECIALIZE" }, { 15, "RITUAL_ACTIVATE_PORTAL" }, { 16, "QUEST_COMPLETE" },
            { 17, "WEAPON_DAMAGE_NOSCHOOL" }, { 18, "RESURRECT" }, { 19, "ADD_EXTRA_ATTACKS" }, { 20, "DODGE" }, { 21, "EVADE" }, { 22, "PARRY" },
            { 23, "BLOCK" }, { 24, "CREATE_ITEM" }, { 25, "WEAPON" }, { 26, "DEFENSE" }, { 27, "PERSISTENT_AREA_AURA" }, { 28, "SUMMON" },
            { 29, "LEAP" }, { 30, "ENERGIZE" }, { 31, "WEAPON_PERCENT_DAMAGE" }, { 32, "TRIGGER_MISSILE" }, { 33, "OPEN_LOCK" },
            { 34, "SUMMON_CHANGE_ITEM" }, { 35, "APPLY_AREA_AURA_PARTY" }, { 36, "LEARN_SPELL" }, { 37, "SPELL_DEFENSE" }, { 38, "DISPEL" },
            { 39, "LANGUAGE" }, { 40, "DUAL_WIELD" }, { 41, "JUMP" }, { 42, "JUMP_DEST" }, { 43, "TELEPORT_UNITS_FACE_CASTER" }, { 44, "SKILL_STEP" },
            { 45, "PLAY_MOVIE" }, { 46, "SPAWN" }, { 47, "TRADE_SKILL" }, { 48, "STEALTH" }, { 49, "DETECT" }, { 50, "TRANS_DOOR" },
            { 51, "FORCE_CRITICAL_HIT" }, { 52, "GUARANTEE_HIT" }, { 53, "ENCHANT_ITEM" }, { 54, "ENCHANT_ITEM_TEMPORARY" }, { 55, "TAMECREATURE" },
            { 56, "SUMMON_PET" }, { 57, "LEARN_PET_SPELL" }, { 58, "WEAPON_DAMAGE" }, { 59, "CREATE_RANDOM_ITEM" }, { 60, "PROFICIENCY" },
            { 61, "SEND_EVENT" }, { 62, "POWER_BURN" }, { 63, "THREAT" }, { 64, "TRIGGER_SPELL" }, { 65, "APPLY_AREA_AURA_RAID" },
            { 66, "CREATE_MANA_GEM" }, { 67, "HEAL_MAX_HEALTH" }, { 68, "INTERRUPT_CAST" }, { 69, "DISTRACT" }, { 70, "PULL" }, { 71, "PICKPOCKET" },
            { 72, "ADD_FARSIGHT" }, { 73, "UNTRAIN_TALENTS" }, { 74, "APPLY_GLYPH" }, { 75, "HEAL_MECHANICAL" }, { 76, "SUMMON_OBJECT_WILD" },
            { 77, "SCRIPT_EFFECT" }, { 78, "ATTACK" }, { 79, "SANCTUARY" }, { 80, "ADD_COMBO_POINTS" }, { 81, "CREATE_HOUSE" }, { 82, "BIND_SIGHT" },
            { 83, "DUEL" }, { 84, "STUCK" }, { 85, "SUMMON_PLAYER" }, { 86, "ACTIVATE_OBJECT" }, { 87, "GAMEOBJECT_DAMAGE" },
            { 88, "GAMEOBJECT_REPAIR" }, { 89, "GAMEOBJECT_SET_DESTRUCTION_STATE" }, { 90, "KILL_CREDIT" }, { 91, "THREAT_ALL" },
            { 92, "ENCHANT_HELD_ITEM" }, { 93, "FORCE_DESELECT" }, { 94, "SELF_RESURRECT" }, { 95, "SKINNING" }, { 96, "CHARGE" },
            { 97, "CAST_BUTTON" }, { 98, "KNOCK_BACK" }, { 99, "DISENCHANT" }, { 100, "INEBRIATE" }, { 101, "FEED_PET" }, { 102, "DISMISS_PET" },
            { 103, "REPUTATION" }, { 104, "SUMMON_OBJECT_SLOT1" }, { 105, "SUMMON_OBJECT_SLOT2" }, { 106, "SUMMON_OBJECT_SLOT3" },
            { 107, "SUMMON_OBJECT_SLOT4" }, { 108, "DISPEL_MECHANIC" }, { 109, "RESURRECT_PET" }, { 110, "DESTROY_ALL_TOTEMS" },
            { 111, "DURABILITY_DAMAGE" }, { 112, "EFFECT_112" }, { 113, "RESURRECT_NEW" }, { 114, "ATTACK_ME" }, { 115, "DURABILITY_DAMAGE_PCT" },
            { 116, "SKIN_PLAYER_CORPSE" }, { 117, "SPIRIT_HEAL" }, { 118, "SKILL" }, { 119, "APPLY_AREA_AURA_PET" }, { 120, "TELEPORT_GRAVEYARD" },
            { 121, "NORMALIZED_WEAPON_DMG" }, { 122, "EFFECT_122" }, { 123, "SEND_TAXI" }, { 124, "PULL_TOWARDS" }, { 125, "MODIFY_THREAT_PERCENT" },
            { 126, "STEAL_BENEFICIAL_BUFF" }, { 127, "PROSPECTING" }, { 128, "APPLY_AREA_AURA_FRIEND" }, { 129, "APPLY_AREA_AURA_ENEMY" },
            { 130, "REDIRECT_THREAT" }, { 131, "PLAY_SOUND" }, { 132, "PLAY_MUSIC" }, { 133, "UNLEARN_SPECIALIZATION" }, { 134, "KILL_CREDIT2" },
            { 135, "CALL_PET" }, { 136, "HEAL_PCT" }, { 137, "ENERGIZE_PCT" }, { 138, "LEAP_BACK" }, { 139, "CLEAR_QUEST" }, { 140, "FORCE_CAST" },
            { 141, "FORCE_CAST_WITH_VALUE" }, { 142, "TRIGGER_SPELL_WITH_VALUE" }, { 143, "APPLY_AREA_AURA_OWNER" }, { 144, "KNOCK_BACK_DEST" },
            { 145, "PULL_TOWARDS_DEST" }, { 146, "ACTIVATE_RUNE" }, { 147, "QUEST_FAIL" }, { 148, "TRIGGER_MISSILE_SPELL_WITH_VALUE" },
            { 149, "CHARGE_DEST" }, { 150, "QUEST_START" }, { 151, "TRIGGER_SPELL_2" }, { 152, "SUMMON_RAF_FRIEND" }, { 153, "CREATE_TAMED_PET" },
            { 154, "DISCOVER_TAXI" }, { 155, "TITAN_GRIP" }, { 156, "ENCHANT_ITEM_PRISMATIC" }, { 157, "CREATE_ITEM_2" }, { 158, "MILLING" },
            { 159, "ALLOW_RENAME_PET" }, { 160, "EFFECT_160" }, { 161, "TALENT_SPEC_COUNT" }, { 162, "TALENT_SPEC_SELECT" }, { 163, "EFFECT_163" },
            { 164, "REMOVE_AURA" }, { 165, "DAMAGE_FROM_MAX_HEALTH_PCT" }, { 166, "GIVE_CURRENCY" }, { 167, "EFFECT_167" }, { 168, "EFFECT_168" },
            { 169, "DESTROY_ITEM" }, { 170, "EFFECT_170" }, { 171, "EFFECT_171" }, { 172, "RESURRECT_WITH_AURA" }, { 173, "UNLOCK_GUILD_VAULT_TAB" },
            { 174, "EFFECT_174" }, { 175, "EFFECT_175" }, { 176, "EFFECT_176" }, { 177, "EFFECT_177" }, { 178, "EFFECT_178" },
            { 179, "CREATE_AREATRIGGER" }, { 180, "EFFECT_180" }, { 181, "REMOVE_TALENT" }, { 182, "EFFECT_182" }, { 200, "HEAL_BATTLEPET_PCT" },
            { 201, "BATTLE_PET_UNLOCK" },
        };
        constexpr EnumEntry kMopAuras[] = {
            { 0, "NONE" }, { 1, "BIND_SIGHT" }, { 2, "MOD_POSSESS" }, { 3, "PERIODIC_DAMAGE" }, { 4, "DUMMY" }, { 5, "MOD_CONFUSE" },
            { 6, "MOD_CHARM" }, { 7, "MOD_FEAR" }, { 8, "PERIODIC_HEAL" }, { 9, "MOD_ATTACKSPEED" }, { 10, "MOD_THREAT" }, { 11, "MOD_TAUNT" },
            { 12, "MOD_STUN" }, { 13, "MOD_DAMAGE_DONE" }, { 14, "MOD_DAMAGE_TAKEN" }, { 15, "DAMAGE_SHIELD" }, { 16, "MOD_STEALTH" },
            { 17, "MOD_STEALTH_DETECT" }, { 18, "MOD_INVISIBILITY" }, { 19, "MOD_INVISIBILITY_DETECT" }, { 20, "OBS_MOD_HEALTH" },
            { 21, "OBS_MOD_POWER" }, { 22, "MOD_RESISTANCE" }, { 23, "PERIODIC_TRIGGER_SPELL" }, { 24, "PERIODIC_ENERGIZE" }, { 25, "MOD_PACIFY" },
            { 26, "MOD_ROOT" }, { 27, "MOD_SILENCE" }, { 28, "REFLECT_SPELLS" }, { 29, "MOD_STAT" }, { 30, "MOD_SKILL" },
            { 31, "MOD_INCREASE_SPEED" }, { 32, "MOD_INCREASE_MOUNTED_SPEED" }, { 33, "MOD_DECREASE_SPEED" }, { 34, "MOD_INCREASE_HEALTH" },
            { 35, "MOD_INCREASE_MAX_POWER_FLAT" }, { 36, "MOD_SHAPESHIFT" }, { 37, "EFFECT_IMMUNITY" }, { 38, "STATE_IMMUNITY" },
            { 39, "SCHOOL_IMMUNITY" }, { 40, "DAMAGE_IMMUNITY" }, { 41, "DISPEL_IMMUNITY" }, { 42, "PROC_TRIGGER_SPELL" },
            { 43, "PROC_TRIGGER_DAMAGE" }, { 44, "TRACK_CREATURES" }, { 45, "TRACK_RESOURCES" }, { 46, "AURA_46" }, { 47, "MOD_PARRY_PERCENT" },
            { 48, "AURA_48" }, { 49, "MOD_DODGE_PERCENT" }, { 50, "MOD_CRITICAL_HEALING_AMOUNT" }, { 51, "MOD_BLOCK_PERCENT" },
            { 52, "MOD_WEAPON_CRIT_PERCENT" }, { 53, "PERIODIC_LEECH" }, { 54, "MOD_HIT_CHANCE" }, { 55, "MOD_SPELL_HIT_CHANCE" },
            { 56, "TRANSFORM" }, { 57, "MOD_SPELL_CRIT_CHANCE" }, { 58, "MOD_INCREASE_SWIM_SPEED" }, { 59, "MOD_DAMAGE_DONE_CREATURE" },
            { 60, "MOD_PACIFY_SILENCE" }, { 61, "MOD_SCALE" }, { 62, "PERIODIC_HEALTH_FUNNEL" }, { 63, "AURA_63" }, { 64, "PERIODIC_MANA_LEECH" },
            { 65, "MOD_CASTING_SPEED_NOT_STACK" }, { 66, "FEIGN_DEATH" }, { 67, "MOD_DISARM" }, { 68, "MOD_STALKED" }, { 69, "SCHOOL_ABSORB" },
            { 70, "EXTRA_ATTACKS" }, { 71, "AURA_71" }, { 72, "MOD_POWER_COST_SCHOOL_PCT" }, { 73, "MOD_POWER_COST_SCHOOL" },
            { 74, "REFLECT_SPELLS_SCHOOL" }, { 75, "MOD_LANGUAGE" }, { 76, "FAR_SIGHT" }, { 77, "MECHANIC_IMMUNITY" }, { 78, "MOUNTED" },
            { 79, "MOD_DAMAGE_PERCENT_DONE" }, { 80, "MOD_PERCENT_STAT" }, { 81, "SPLIT_DAMAGE_PCT" }, { 82, "WATER_BREATHING" },
            { 83, "MOD_BASE_RESISTANCE" }, { 84, "MOD_REGEN" }, { 85, "MOD_POWER_REGEN" }, { 86, "CHANNEL_DEATH_ITEM" },
            { 87, "MOD_DAMAGE_PERCENT_TAKEN" }, { 88, "MOD_HEALTH_REGEN_PERCENT" }, { 89, "PERIODIC_DAMAGE_PERCENT" }, { 90, "AURA_90" },
            { 91, "MOD_DETECT_RANGE" }, { 92, "PREVENTS_FLEEING" }, { 93, "MOD_UNATTACKABLE" }, { 94, "INTERRUPT_REGEN" }, { 95, "GHOST" },
            { 96, "SPELL_MAGNET" }, { 97, "MANA_SHIELD" }, { 98, "MOD_SKILL_TALENT" }, { 99, "MOD_ATTACK_POWER" }, { 100, "AURAS_VISIBLE" },
            { 101, "MOD_RESISTANCE_PCT" }, { 102, "MOD_MELEE_ATTACK_POWER_VERSUS" }, { 103, "MOD_TOTAL_THREAT" }, { 104, "WATER_WALK" },
            { 105, "FEATHER_FALL" }, { 106, "HOVER" }, { 107, "ADD_FLAT_MODIFIER" }, { 108, "ADD_PCT_MODIFIER" }, { 109, "ADD_TARGET_TRIGGER" },
            { 110, "MOD_POWER_REGEN_PERCENT" }, { 111, "ADD_CASTER_HIT_TRIGGER" }, { 112, "OVERRIDE_CLASS_SCRIPTS" },
            { 113, "MOD_RANGED_DAMAGE_TAKEN" }, { 114, "MOD_RANGED_DAMAGE_TAKEN_PCT" }, { 115, "MOD_HEALING" }, { 116, "MOD_REGEN_DURING_COMBAT" },
            { 117, "MOD_MECHANIC_RESISTANCE" }, { 118, "MOD_HEALING_PCT" }, { 119, "AURA_119" }, { 120, "UNTRACKABLE" }, { 121, "EMPATHY" },
            { 122, "MOD_OFFHAND_DAMAGE_PCT" }, { 123, "MOD_TARGET_RESISTANCE" }, { 124, "MOD_RANGED_ATTACK_POWER" },
            { 125, "MOD_MELEE_DAMAGE_TAKEN" }, { 126, "MOD_MELEE_DAMAGE_TAKEN_PCT" }, { 127, "RANGED_ATTACK_POWER_ATTACKER_BONUS" },
            { 128, "MOD_POSSESS_PET" }, { 129, "MOD_SPEED_ALWAYS" }, { 130, "MOD_MOUNTED_SPEED_ALWAYS" }, { 131, "MOD_RANGED_ATTACK_POWER_VERSUS" },
            { 132, "MOD_INCREASE_ENERGY_PERCENT" }, { 133, "MOD_INCREASE_HEALTH_PERCENT" }, { 134, "MOD_MANA_REGEN_INTERRUPT" },
            { 135, "MOD_HEALING_DONE" }, { 136, "MOD_HEALING_DONE_PERCENT" }, { 137, "MOD_TOTAL_STAT_PERCENTAGE" }, { 138, "MOD_MELEE_HASTE" },
            { 139, "FORCE_REACTION" }, { 140, "MOD_RANGED_HASTE" }, { 141, "AURA_141" }, { 142, "MOD_BASE_RESISTANCE_PCT" },
            { 143, "MOD_RESISTANCE_EXCLUSIVE" }, { 144, "SAFE_FALL" }, { 145, "MOD_PET_TALENT_POINTS" }, { 146, "ALLOW_TAME_PET_TYPE" },
            { 147, "MECHANIC_IMMUNITY_MASK" }, { 148, "RETAIN_COMBO_POINTS" }, { 149, "REDUCE_PUSHBACK" }, { 150, "MOD_SHIELD_BLOCKVALUE_PCT" },
            { 151, "TRACK_STEALTHED" }, { 152, "MOD_DETECTED_RANGE" }, { 153, "AURA_153" }, { 154, "MOD_STEALTH_LEVEL" }, { 155, "AURA_155" },
            { 156, "MOD_REPUTATION_GAIN" }, { 157, "AURA_157" }, { 158, "MOD_SHIELD_BLOCKVALUE" }, { 159, "NO_PVP_CREDIT" }, { 160, "AURA_160" },
            { 161, "MOD_HEALTH_REGEN_IN_COMBAT" }, { 162, "POWER_BURN" }, { 163, "MOD_CRIT_DAMAGE_BONUS" }, { 164, "AURA_164" },
            { 165, "MELEE_ATTACK_POWER_ATTACKER_BONUS" }, { 166, "MOD_ATTACK_POWER_PCT" }, { 167, "MOD_RANGED_ATTACK_POWER_PCT" },
            { 168, "MOD_DAMAGE_DONE_VERSUS" }, { 169, "AURA_169" }, { 170, "DETECT_AMORE" }, { 171, "MOD_SPEED_NOT_STACK" },
            { 172, "MOD_MOUNTED_SPEED_NOT_STACK" }, { 173, "AURA_173" }, { 174, "MOD_SPELL_DAMAGE_OF_STAT_PERCENT" },
            { 175, "MOD_SPELL_HEALING_OF_STAT_PERCENT" }, { 176, "SPIRIT_OF_REDEMPTION" }, { 177, "AOE_CHARM" }, { 178, "AURA_178" },
            { 179, "MOD_ATTACKER_SPELL_CRIT_CHANCE" }, { 180, "MOD_FLAT_SPELL_DAMAGE_VERSUS" }, { 181, "AURA_181" }, { 182, "AURA_182" },
            { 183, "MOD_CRITICAL_THREAT" }, { 184, "MOD_ATTACKER_MELEE_HIT_CHANCE" }, { 185, "MOD_ATTACKER_RANGED_HIT_CHANCE" },
            { 186, "MOD_ATTACKER_SPELL_HIT_CHANCE" }, { 187, "MOD_ATTACKER_MELEE_CRIT_CHANCE" }, { 188, "AURA_188" }, { 189, "MOD_RATING" },
            { 190, "MOD_FACTION_REPUTATION_GAIN" }, { 191, "USE_NORMAL_MOVEMENT_SPEED" }, { 192, "MOD_MELEE_RANGED_HASTE" }, { 193, "MELEE_SLOW" },
            { 194, "MOD_TARGET_ABSORB_SCHOOL" }, { 195, "MOD_TARGET_ABILITY_ABSORB_SCHOOL" }, { 196, "MOD_COOLDOWN" },
            { 197, "MOD_ATTACKER_SPELL_AND_WEAPON_CRIT_CHANCE" }, { 198, "AURA_198" }, { 199, "AURA_199" }, { 200, "MOD_XP_PCT" }, { 201, "FLY" },
            { 202, "IGNORE_COMBAT_RESULT" }, { 203, "MOD_ATTACKER_MELEE_CRIT_DAMAGE" }, { 204, "MOD_ATTACKER_RANGED_CRIT_DAMAGE" },
            { 205, "MOD_SCHOOL_CRIT_DMG_TAKEN" }, { 206, "MOD_INCREASE_VEHICLE_FLIGHT_SPEED" }, { 207, "MOD_INCREASE_MOUNTED_FLIGHT_SPEED" },
            { 208, "MOD_INCREASE_FLIGHT_SPEED" }, { 209, "MOD_MOUNTED_FLIGHT_SPEED_ALWAYS" }, { 210, "MOD_VEHICLE_SPEED_ALWAYS" },
            { 211, "MOD_FLIGHT_SPEED_NOT_STACK" }, { 212, "AURA_212" }, { 213, "MOD_RAGE_FROM_DAMAGE_DEALT" }, { 214, "AURA_214" },
            { 215, "ARENA_PREPARATION" }, { 216, "HASTE_SPELLS" }, { 217, "MOD_MELEE_HASTE_2" }, { 218, "HASTE_RANGED" }, { 219, "AURA_219" },
            { 220, "MOD_RATING_FROM_STAT" }, { 221, "MOD_DETAUNT" }, { 222, "AURA_222" }, { 223, "RAID_PROC_FROM_CHARGE" }, { 224, "AURA_224" },
            { 225, "RAID_PROC_FROM_CHARGE_WITH_VALUE" }, { 226, "PERIODIC_DUMMY" }, { 227, "PERIODIC_TRIGGER_SPELL_WITH_VALUE" },
            { 228, "DETECT_STEALTH" }, { 229, "MOD_AOE_DAMAGE_AVOIDANCE" }, { 230, "MOD_MAX_HEALTH" }, { 231, "PROC_TRIGGER_SPELL_WITH_VALUE" },
            { 232, "MECHANIC_DURATION_MOD" }, { 233, "CHANGE_MODEL_FOR_ALL_HUMANOIDS" }, { 234, "MECHANIC_DURATION_MOD_NOT_STACK" },
            { 235, "MOD_DISPEL_RESIST" }, { 236, "CONTROL_VEHICLE" }, { 237, "AURA_237" }, { 238, "AURA_238" }, { 239, "MOD_SCALE_2" },
            { 240, "MOD_EXPERTISE" }, { 241, "FORCE_MOVE_FORWARD" }, { 242, "AURA_242" }, { 243, "MOD_FACTION" }, { 244, "COMPREHEND_LANGUAGE" },
            { 245, "MOD_AURA_DURATION_BY_DISPEL" }, { 246, "AURA_246" }, { 247, "CLONE_CASTER" }, { 248, "MOD_COMBAT_RESULT_CHANCE" },
            { 249, "CONVERT_RUNE" }, { 250, "MOD_INCREASE_HEALTH_2" }, { 251, "MOD_ENEMY_DODGE" }, { 252, "MOD_SPEED_SLOW_ALL" },
            { 253, "MOD_BLOCK_CRIT_CHANCE" }, { 254, "MOD_DISARM_OFFHAND" }, { 255, "MOD_MECHANIC_DAMAGE_TAKEN_PERCENT" }, { 256, "AURA_256" },
            { 257, "AURA_257" }, { 258, "AURA_258" }, { 259, "MOD_HOT_PCT" }, { 260, "SCREEN_EFFECT" }, { 261, "PHASE" },
            { 262, "ABILITY_IGNORE_AURASTATE" }, { 263, "ALLOW_ONLY_ABILITY" }, { 264, "AURA_264" }, { 265, "AURA_265" }, { 266, "AURA_266" },
            { 267, "MOD_IMMUNE_AURA_APPLY_SCHOOL" }, { 268, "AURA_268" }, { 269, "MOD_IGNORE_TARGET_RESIST" }, { 270, "AURA_270" },
            { 271, "MOD_DAMAGE_FROM_CASTER" }, { 272, "IGNORE_MELEE_RESET" }, { 273, "X_RAY" }, { 274, "AURA_274" }, { 275, "MOD_IGNORE_SHAPESHIFT" },
            { 276, "MOD_DAMAGE_DONE_FOR_MECHANIC" }, { 277, "AURA_277" }, { 278, "MOD_DISARM_RANGED" }, { 279, "INITIALIZE_IMAGES" },
            { 280, "MOD_ARMOR_PENETRATION_PCT" }, { 281, "MOD_HONOR_GAIN_PCT" }, { 282, "MOD_BASE_HEALTH_PCT" }, { 283, "MOD_HEALING_RECEIVED" },
            { 284, "LINKED" }, { 285, "AURA_285" }, { 286, "ABILITY_PERIODIC_CRIT" }, { 287, "DEFLECT_SPELLS" }, { 288, "IGNORE_HIT_DIRECTION" },
            { 289, "AURA_289" }, { 290, "MOD_CRIT_PCT" }, { 291, "MOD_XP_QUEST_PCT" }, { 292, "AURA_292" }, { 293, "OVERRIDE_SPELLS" },
            { 294, "PREVENT_REGENERATE_POWER" }, { 295, "AURA_295" }, { 296, "SET_VEHICLE_ID" }, { 297, "BLOCK_SPELL_FAMILY" },
            { 298, "STRANGULATE" }, { 299, "AURA_299" }, { 300, "SHARE_DAMAGE_PCT" }, { 301, "SCHOOL_HEAL_ABSORB" }, { 302, "AURA_302" },
            { 303, "MOD_DAMAGE_DONE_VERSUS_AURASTATE" }, { 304, "MOD_FAKE_INEBRIATE" }, { 305, "MOD_MINIMUM_SPEED" }, { 306, "AURA_306" },
            { 307, "AURA_307" }, { 308, "MOD_CRIT_CHANCE_FOR_CASTER" }, { 309, "AURA_309" }, { 310, "MOD_CREATURE_AOE_DAMAGE_AVOIDANCE" },
            { 311, "AURA_311" }, { 312, "ANIM_REPLACEMENT_SET" }, { 313, "AURA_313" }, { 314, "PREVENT_RESURRECTION" }, { 315, "UNDERWATER_WALKING" },
            { 316, "AURA_316" }, { 317, "MOD_SPELL_POWER_PCT" }, { 318, "MASTERY" }, { 319, "MOD_MELEE_HASTE_3" }, { 320, "MOD_RANGED_HASTE_2" },
            { 321, "AURA_321" }, { 322, "INTERFERE_TARGETTING" }, { 323, "AURA_323" }, { 324, "AURA_324" }, { 325, "AURA_325" },
            { 326, "PHASE_GROUP" }, { 327, "AURA_327" }, { 328, "PROC_ON_POWER_AMOUNT" }, { 329, "MOD_RUNE_REGEN_SPEED" },
            { 330, "CAST_WHILE_WALKING" }, { 331, "FORCE_WEATHER" }, { 332, "OVERRIDE_ACTIONBAR_SPELLS" }, { 333, "OVERRIDE_ACTIONBAR_SPELLS_2" },
            { 334, "MOD_BLIND" }, { 335, "AURA_335" }, { 336, "MOD_FLYING_RESTRICTIONS" }, { 337, "MOD_VENDOR_ITEMS_PRICES" },
            { 338, "MOD_DURABILITY_LOSS" }, { 339, "INCREASE_SKILL_GAIN_CHANCE" }, { 340, "MOD_RESURRECTED_HEALTH_BY_GUILD_MEMBER" },
            { 341, "MOD_SPELL_CATEGORY_COOLDOWN" }, { 342, "MOD_MELEE_RANGED_HASTE_2" }, { 343, "AURA_343" }, { 344, "MOD_AUTOATTACK_DAMAGE" },
            { 345, "BYPASS_ARMOR_FOR_CASTER" }, { 346, "ENABLE_ALT_POWER" }, { 347, "MOD_SPELL_COOLDOWN_BY_HASTE" },
            { 348, "DEPOSIT_BONUS_MONEY_IN_GUILD_BANK_ON_LOOT" }, { 349, "MOD_CURRENCY_GAIN" }, { 350, "MOD_GATHERING_ITEMS_GAINED_PERCENT" },
            { 351, "AURA_351" }, { 352, "ENABLE_WORGER_ALTERED_FORM" }, { 353, "MOD_CAMOUFLAGE" }, { 354, "AURA_354" }, { 355, "AURA_355" },
            { 356, "MOD_DAMAGE_DONE_BY_MANA_PCT" }, { 357, "ENABLE_BOSS1_UNIT_FRAME" }, { 358, "WORGEN_ALTERED_FORM" }, { 359, "AURA_359" },
            { 360, "PROC_TRIGGER_SPELL_COPY" }, { 361, "PROC_TRIGGER_SPELL_2" }, { 362, "AURA_362" }, { 363, "MOD_NEXT_SPELL" }, { 364, "AURA_364" },
            { 366, "OVERRIDE_SPELL_POWER_BY_AP_PCT" }, { 367, "OVERRIDE_AUTOATTACK_WITH_SPELL" }, { 368, "AURA_368" },
            { 369, "ENABLE_POWER_BAR_TIMER" }, { 370, "SET_FAIR_FAR_CLIP" }, { 371, "AURA_371" }, { 372, "AURA_372" }, { 373, "AURA_373" },
            { 374, "MODIFY_FALL_DAMAGE_PCT" }, { 376, "MOD_CURRENCY_GAIN2" }, { 377, "CAST_WHILE_WALKING2" }, { 379, "AURA_379" },
            { 381, "AURA_381" }, { 382, "AURA_382" }, { 383, "IGNORE_SPELL_COOLDOWN" }, { 385, "AURA_385" }, { 386, "AURA_386" }, { 387, "AURA_387" },
            { 388, "AURA_388" }, { 393, "AURA_393" }, { 394, "AURA_394" }, { 395, "AREA_TRIGGER" }, { 396, "AURA_396" }, { 397, "AURA_397" },
            { 398, "AURA_398" }, { 400, "MOD_SKILL_2" }, { 401, "AURA_401" }, { 402, "AURA_402" }, { 403, "AURA_403" },
            { 404, "OVERRIDE_AP_BY_SPELL_POWER_PCT" }, { 405, "AURA_405" }, { 406, "AURA_406" }, { 407, "MOD_FEAR_2" }, { 408, "AURA_408" },
            { 409, "AURA_409" }, { 410, "AURA_410" }, { 411, "MOD_CHARGES" }, { 412, "AURA_412" }, { 413, "AURA_413" }, { 414, "AURA_414" },
            { 415, "AURA_415" }, { 416, "AURA_416" }, { 417, "AURA_417" }, { 418, "MOD_MAX_POWER" }, { 419, "AURA_419" }, { 420, "MOD_PET_XP_PCT" },
            { 421, "AURA_421" }, { 422, "AURA_422" }, { 423, "AURA_423" }, { 424, "AURA_424" }, { 426, "AURA_426" }, { 427, "AURA_427" },
            { 428, "AURA_428" }, { 429, "AURA_429" }, { 430, "AURA_430" }, { 431, "AURA_431" }, { 432, "AURA_432" }, { 434, "AURA_434" },
            { 436, "AURA_436" }, { 437, "AURA_437" },
        };
        constexpr EnumEntry kMopTargets[] = {
            { 1, "UNIT_CASTER" }, { 2, "UNIT_NEARBY_ENEMY" }, { 3, "UNIT_NEARBY_PARTY" }, { 4, "UNIT_NEARBY_ALLY" }, { 5, "UNIT_PET" },
            { 6, "UNIT_TARGET_ENEMY" }, { 7, "UNIT_SRC_AREA_ENTRY" }, { 8, "UNIT_DEST_AREA_ENTRY" }, { 9, "DEST_HOME" },
            { 11, "UNIT_SRC_AREA_UNK_11" }, { 15, "UNIT_SRC_AREA_ENEMY" }, { 16, "UNIT_DEST_AREA_ENEMY" }, { 17, "DEST_DB" }, { 18, "DEST_CASTER" },
            { 20, "UNIT_CASTER_AREA_PARTY" }, { 21, "UNIT_TARGET_ALLY" }, { 22, "SRC_CASTER" }, { 23, "GAMEOBJECT_TARGET" },
            { 24, "UNIT_CONE_ENEMY_24" }, { 25, "UNIT_TARGET_ANY" }, { 26, "GAMEOBJECT_ITEM_TARGET" }, { 27, "UNIT_MASTER" },
            { 28, "DEST_DYNOBJ_ENEMY" }, { 29, "DEST_DYNOBJ_ALLY" }, { 30, "UNIT_SRC_AREA_ALLY" }, { 31, "UNIT_DEST_AREA_ALLY" },
            { 32, "DEST_CASTER_SUMMON" }, { 33, "UNIT_SRC_AREA_PARTY" }, { 34, "UNIT_DEST_AREA_PARTY" }, { 35, "UNIT_TARGET_PARTY" },
            { 36, "DEST_CASTER_UNK_36" }, { 37, "UNIT_LASTTARGET_AREA_PARTY" }, { 38, "UNIT_NEARBY_ENTRY" }, { 39, "DEST_CASTER_FISHING" },
            { 40, "GAMEOBJECT_NEARBY_ENTRY" }, { 41, "DEST_CASTER_FRONT_RIGHT" }, { 42, "DEST_CASTER_BACK_RIGHT" }, { 43, "DEST_CASTER_BACK_LEFT" },
            { 44, "DEST_CASTER_FRONT_LEFT" }, { 45, "UNIT_TARGET_CHAINHEAL_ALLY" }, { 46, "DEST_NEARBY_ENTRY" }, { 47, "DEST_CASTER_FRONT" },
            { 48, "DEST_CASTER_BACK" }, { 49, "DEST_CASTER_RIGHT" }, { 50, "DEST_CASTER_LEFT" }, { 51, "GAMEOBJECT_SRC_AREA" },
            { 52, "GAMEOBJECT_DEST_AREA" }, { 53, "DEST_TARGET_ENEMY" }, { 54, "UNIT_CONE_ENEMY_54" }, { 55, "DEST_CASTER_FRONT_LEAP" },
            { 56, "UNIT_CASTER_AREA_RAID" }, { 57, "UNIT_TARGET_RAID" }, { 58, "UNIT_NEARBY_RAID" }, { 59, "UNIT_CONE_ALLY" },
            { 60, "UNIT_CONE_ENTRY" }, { 61, "UNIT_TARGET_AREA_RAID_CLASS" }, { 62, "UNK_62" }, { 63, "DEST_TARGET_ANY" },
            { 64, "DEST_TARGET_FRONT" }, { 65, "DEST_TARGET_BACK" }, { 66, "DEST_TARGET_RIGHT" }, { 67, "DEST_TARGET_LEFT" },
            { 68, "DEST_TARGET_FRONT_RIGHT" }, { 69, "DEST_TARGET_BACK_RIGHT" }, { 70, "DEST_TARGET_BACK_LEFT" }, { 71, "DEST_TARGET_FRONT_LEFT" },
            { 72, "DEST_CASTER_RANDOM" }, { 73, "DEST_CASTER_RADIUS" }, { 74, "DEST_TARGET_RANDOM" }, { 75, "DEST_TARGET_RADIUS" },
            { 76, "DEST_CHANNEL_TARGET" }, { 77, "UNIT_CHANNEL_TARGET" }, { 78, "DEST_DEST_FRONT" }, { 79, "DEST_DEST_BACK" },
            { 80, "DEST_DEST_RIGHT" }, { 81, "DEST_DEST_LEFT" }, { 82, "DEST_DEST_FRONT_RIGHT" }, { 83, "DEST_DEST_BACK_RIGHT" },
            { 84, "DEST_DEST_BACK_LEFT" }, { 85, "DEST_DEST_FRONT_LEFT" }, { 86, "DEST_DEST_RANDOM" }, { 87, "DEST_DEST" },
            { 88, "DEST_DYNOBJ_NONE" }, { 89, "DEST_TRAJ" }, { 90, "UNIT_TARGET_MINIPET" }, { 91, "DEST_DEST_RADIUS" }, { 92, "UNIT_SUMMONER" },
            { 93, "CORPSE_SRC_AREA_ENEMY" }, { 94, "UNIT_VEHICLE" }, { 95, "UNIT_TARGET_PASSENGER" }, { 96, "UNIT_PASSENGER_0" },
            { 97, "UNIT_PASSENGER_1" }, { 98, "UNIT_PASSENGER_2" }, { 99, "UNIT_PASSENGER_3" }, { 100, "UNIT_PASSENGER_4" },
            { 101, "UNIT_PASSENGER_5" }, { 102, "UNIT_PASSENGER_6" }, { 103, "UNIT_PASSENGER_7" }, { 104, "UNIT_CONE_ENEMY_104" },
            { 105, "UNIT_UNK_105" }, { 106, "DEST_CHANNEL_CASTER" }, { 107, "UNK_DEST_AREA_UNK_107" }, { 108, "GAMEOBJECT_CONE" },
            { 110, "DEST_UNK_110" }, { 111, "UNK_111" }, { 112, "UNK_112" }, { 113, "UNK_113" }, { 114, "UNK_114" }, { 115, "UNK_115" },
            { 116, "UNK_116" }, { 117, "UNK_117" }, { 118, "UNIT_TARGET_PARTY_TARGET_RAID" }, { 119, "UNK_119" }, { 120, "UNK_120" },
            { 121, "UNK_121" }, { 122, "UNK_122" }, { 123, "UNK_123" }, { 124, "UNK_124" }, { 125, "UNK_125" }, { 126, "UNK_126" },
            { 127, "UNK_127" }, { 128, "UNK_128" }, { 129, "UNIT_CONE_ENEMY_129" }, { 130, "UNK_130" }, { 131, "UNK_131" }, { 132, "UNK_132" },
            { 133, "UNK_133" }, { 134, "UNK_134" }, { 135, "UNK_135" }, { 136, "UNK_136" }, { 137, "DEST_CASTER_MOVEMENT_DIR" }, { 138, "UNK_138" },
            { 139, "UNK_139" }, { 140, "UNK_140" }, { 141, "UNK_141" }, { 142, "UNK_142" }, { 143, "UNK_143" },
        };
        constexpr EnumEntry kMopModOps[] = {
            { 0, "DAMAGE" }, { 1, "DURATION" }, { 2, "THREAT" }, { 3, "EFFECT1" }, { 4, "CHARGES" }, { 5, "RANGE" }, { 6, "RADIUS" },
            { 7, "CRITICAL_CHANCE" }, { 8, "ALL_EFFECTS" }, { 9, "NOT_LOSE_CASTING_TIME" }, { 10, "CASTING_TIME" }, { 11, "COOLDOWN" },
            { 12, "EFFECT2" }, { 13, "IGNORE_ARMOR" }, { 14, "COST" }, { 15, "CRIT_DAMAGE_BONUS" }, { 16, "RESIST_MISS_CHANCE" },
            { 17, "JUMP_TARGETS" }, { 18, "CHANCE_OF_SUCCESS" }, { 19, "ACTIVATION_TIME" }, { 20, "DAMAGE_MULTIPLIER" }, { 21, "GLOBAL_COOLDOWN" },
            { 22, "DOT" }, { 23, "EFFECT3" }, { 24, "BONUS_MULTIPLIER" }, { 26, "PROC_PER_MINUTE" }, { 27, "VALUE_MULTIPLIER" },
            { 28, "RESIST_DISPEL_CHANCE" }, { 29, "CRIT_DAMAGE_BONUS_2" }, { 30, "SPELL_COST_REFUND_ON_FAIL" }, { 31, "CHARGES2" }, { 32, "EFFECT4" },
            { 33, "EFFECT5" }, { 35, "UNK_35" },
        };
        constexpr EnumEntry kMopAuraStates[] = {
            { 0, "NONE" }, { 1, "DEFENSE" }, { 2, "HEALTHLESS_20_PERCENT" }, { 3, "BERSERKING" }, { 4, "FROZEN" }, { 5, "JUDGEMENT" },
            { 6, "UNKNOWN6" }, { 7, "HUNTER_PARRY" }, { 8, "UNKNOWN8" }, { 9, "UNKNOWN9" }, { 10, "WARRIOR_VICTORY_RUSH" }, { 11, "UNKNOWN11" },
            { 12, "FAERIE_FIRE" }, { 13, "HEALTHLESS_35_PERCENT" }, { 14, "CONFLAGRATE" }, { 15, "SWIFTMEND" }, { 16, "DEADLY_POISON" },
            { 17, "ENRAGE" }, { 18, "BLEEDING" }, { 19, "UNKNOWN19" }, { 20, "UNKNOWN20" }, { 21, "UNKNOWN21" }, { 22, "UNKNOWN22" },
            { 23, "HEALTH_ABOVE_75_PERCENT" },
        };
        constexpr EnumEntry kMopMechanics[] = {
            { 0, "NONE" }, { 1, "CHARM" }, { 2, "DISORIENTED" }, { 3, "DISARM" }, { 4, "DISTRACT" }, { 5, "FEAR" }, { 6, "GRIP" }, { 7, "ROOT" },
            { 8, "SLOW_ATTACK" }, { 9, "SILENCE" }, { 10, "SLEEP" }, { 11, "SNARE" }, { 12, "STUN" }, { 13, "FREEZE" }, { 14, "KNOCKOUT" },
            { 15, "BLEED" }, { 16, "BANDAGE" }, { 17, "POLYMORPH" }, { 18, "BANISH" }, { 19, "SHIELD" }, { 20, "SHACKLE" }, { 21, "MOUNT" },
            { 22, "INFECTED" }, { 23, "TURN" }, { 24, "HORROR" }, { 25, "INVULNERABILITY" }, { 26, "INTERRUPT" }, { 27, "DAZE" }, { 28, "DISCOVERY" },
            { 29, "IMMUNE_SHIELD" }, { 30, "SAPPED" }, { 31, "ENRAGED" }, { 32, "WOUNDED" },
        };
        constexpr EnumEntry kMopSchools[] = {
            { 0, "NORMAL" }, { 1, "HOLY" }, { 2, "FIRE" }, { 3, "NATURE" }, { 4, "FROST" }, { 5, "SHADOW" }, { 6, "ARCANE" },
        };
        constexpr EnumEntry kMopPowers[] = {
            { -2, "HEALTH" }, { 0, "MANA" }, { 1, "RAGE" }, { 2, "FOCUS" }, { 3, "ENERGY" }, { 4, "LIGHT_FORCE" }, { 5, "RUNES" },
            { 6, "RUNIC_POWER" }, { 7, "SOUL_SHARDS" }, { 8, "ECLIPSE" }, { 9, "HOLY_POWER" }, { 10, "ALTERNATE_POWER" }, { 11, "DARK_FORCE" },
            { 12, "CHI" }, { 13, "SHADOW_ORBS" }, { 14, "BURNING_EMBERS" }, { 15, "DEMONIC_FURY" }, { 16, "ARCANE_CHARGES" },
        };
        constexpr EnumEntry kMopDispels[] = {
            { 0, "NONE" }, { 1, "MAGIC" }, { 2, "CURSE" }, { 3, "DISEASE" }, { 4, "POISON" }, { 5, "STEALTH" }, { 6, "INVISIBILITY" }, { 7, "ALL" },
            { 8, "SPE_NPC_ONLY" }, { 9, "ENRAGE" }, { 10, "ZG_TICKET" }, { 11, "OLD_UNUSED" },
        };
        constexpr EnumEntry kMopDefense[] = {
            { 0, "NONE" }, { 1, "MAGIC" }, { 2, "MELEE" }, { 3, "RANGED" },
        };
        // A mask in 5.4.8 (SpellCategories holds 0..7), not an enum; bit 2 has no known name.
        constexpr EnumEntry kMopPrevention[] = {
            { 0, "SILENCE" }, { 1, "PACIFY" },
        };
        constexpr EnumEntry kMopFamilies[] = {
            { 0, "GENERIC" }, { 1, "UNK1" }, { 3, "MAGE" }, { 4, "WARRIOR" }, { 5, "WARLOCK" }, { 6, "PRIEST" }, { 7, "DRUID" }, { 8, "ROGUE" },
            { 9, "HUNTER" }, { 10, "PALADIN" }, { 11, "SHAMAN" }, { 12, "UNK2" }, { 13, "POTION" }, { 15, "DEATHKNIGHT" }, { 17, "PET" },
            { 50, "TOTEMS" }, { 53, "MONK" }, { 57, "WARLOCK_PET" },
        };
        constexpr EnumEntry kMopItemClasses[] = {
            { 0, "CONSUMABLE" }, { 1, "CONTAINER" }, { 2, "WEAPON" }, { 3, "GEM" }, { 4, "ARMOR" }, { 5, "REAGENT" }, { 6, "PROJECTILE" },
            { 7, "TRADE_GOODS" }, { 8, "GENERIC" }, { 9, "RECIPE" }, { 10, "MONEY" }, { 11, "QUIVER" }, { 12, "QUEST" }, { 13, "KEY" },
            { 14, "PERMANENT" }, { 15, "MISCELLANEOUS" }, { 16, "GLYPH" }, { 17, "BATTLE_PET" },
        };
        constexpr EnumEntry kMopWeaponSubclasses[] = {
            { 0, "AXE" }, { 1, "AXE2" }, { 2, "BOW" }, { 3, "GUN" }, { 4, "MACE" }, { 5, "MACE2" }, { 6, "POLEARM" }, { 7, "SWORD" }, { 8, "SWORD2" },
            { 10, "STAFF" }, { 11, "EXOTIC" }, { 12, "EXOTIC2" }, { 13, "FIST_WEAPON" }, { 14, "MISCELLANEOUS" }, { 15, "DAGGER" }, { 16, "THROWN" },
            { 17, "SPEAR" }, { 18, "CROSSBOW" }, { 19, "WAND" }, { 20, "FISHING_POLE" },
        };
        constexpr EnumEntry kMopArmorSubclasses[] = {
            { 0, "MISCELLANEOUS" }, { 1, "CLOTH" }, { 2, "LEATHER" }, { 3, "MAIL" }, { 4, "PLATE" }, { 5, "BUCKLER" }, { 6, "SHIELD" },
            { 7, "LIBRAM" }, { 8, "IDOL" }, { 9, "TOTEM" }, { 10, "SIGIL" }, { 11, "RELIC" },
        };
        constexpr EnumEntry kMopInventoryTypes[] = {
            { 0, "NON_EQUIP" }, { 1, "HEAD" }, { 2, "NECK" }, { 3, "SHOULDERS" }, { 4, "BODY" }, { 5, "CHEST" }, { 6, "WAIST" }, { 7, "LEGS" },
            { 8, "FEET" }, { 9, "WRISTS" }, { 10, "HANDS" }, { 11, "FINGER" }, { 12, "TRINKET" }, { 13, "WEAPON" }, { 14, "SHIELD" },
            { 15, "RANGED" }, { 16, "CLOAK" }, { 17, "2HWEAPON" }, { 18, "BAG" }, { 19, "TABARD" }, { 20, "ROBE" }, { 21, "WEAPONMAINHAND" },
            { 22, "WEAPONOFFHAND" }, { 23, "HOLDABLE" }, { 24, "AMMO" }, { 25, "THROWN" }, { 26, "RANGEDRIGHT" }, { 27, "QUIVER" }, { 28, "RELIC" },
        };
        constexpr EnumEntry kMopItemQuality[] = {
            { 0, "POOR" }, { 1, "NORMAL" }, { 2, "UNCOMMON" }, { 3, "RARE" }, { 4, "EPIC" }, { 5, "LEGENDARY" }, { 6, "ARTIFACT" }, { 7, "HEIRLOOM" },
        };
        constexpr EnumEntry kMopItemBonding[] = {
            { 0, "NO_BIND" }, { 1, "BIND_WHEN_PICKED_UP" }, { 2, "BIND_WHEN_EQUIPED" }, { 3, "BIND_WHEN_USE" }, { 4, "BIND_QUEST_ITEM" },
            { 5, "BIND_QUEST_ITEM1" },
        };
        constexpr EnumEntry kMopItemSpellTrigger[] = {
            { 0, "ON_USE" }, { 1, "ON_EQUIP" }, { 2, "CHANCE_ON_HIT" }, { 4, "SOULSTONE" }, { 5, "ON_NO_DELAY_USE" }, { 6, "LEARN_SPELL_ID" },
        };
        constexpr EnumEntry kMopItemStats[] = {
            { 0, "MANA" }, { 1, "HEALTH" }, { 3, "AGILITY" }, { 4, "STRENGTH" }, { 5, "INTELLECT" }, { 6, "SPIRIT" }, { 7, "STAMINA" },
            { 12, "DEFENSE_SKILL_RATING" }, { 13, "DODGE_RATING" }, { 14, "PARRY_RATING" }, { 15, "BLOCK_RATING" }, { 16, "HIT_MELEE_RATING" },
            { 17, "HIT_RANGED_RATING" }, { 18, "HIT_SPELL_RATING" }, { 19, "CRIT_MELEE_RATING" }, { 20, "CRIT_RANGED_RATING" },
            { 21, "CRIT_SPELL_RATING" }, { 22, "HIT_TAKEN_MELEE_RATING" }, { 23, "HIT_TAKEN_RANGED_RATING" }, { 24, "HIT_TAKEN_SPELL_RATING" },
            { 25, "CRIT_TAKEN_MELEE_RATING" }, { 26, "CRIT_TAKEN_RANGED_RATING" }, { 27, "CRIT_TAKEN_SPELL_RATING" }, { 28, "HASTE_MELEE_RATING" },
            { 29, "HASTE_RANGED_RATING" }, { 30, "HASTE_SPELL_RATING" }, { 31, "HIT_RATING" }, { 32, "CRIT_RATING" }, { 33, "HIT_TAKEN_RATING" },
            { 34, "CRIT_TAKEN_RATING" }, { 35, "RESILIENCE_RATING" }, { 36, "HASTE_RATING" }, { 37, "EXPERTISE_RATING" }, { 38, "ATTACK_POWER" },
            { 39, "RANGED_ATTACK_POWER" }, { 43, "MANA_REGENERATION" }, { 44, "ARMOR_PENETRATION_RATING" }, { 45, "SPELL_POWER" },
            { 46, "HEALTH_REGEN" }, { 47, "SPELL_PENETRATION" }, { 48, "BLOCK_VALUE" }, { 49, "MASTERY_RATING" }, { 50, "EXTRA_ARMOR" },
            { 51, "FIRE_RESISTANCE" }, { 52, "FROST_RESISTANCE" }, { 53, "HOLY_RESISTANCE" }, { 54, "SHADOW_RESISTANCE" },
            { 55, "NATURE_RESISTANCE" }, { 56, "ARCANE_RESISTANCE" }, { 57, "PVP_POWER" },
        };
        constexpr EnumEntry kMopAttr0[] = {
            { 0, "UNK0" }, { 1, "REQ_AMMO" }, { 2, "ON_NEXT_SWING" }, { 3, "IS_REPLENISHMENT" }, { 4, "ABILITY" }, { 5, "TRADESPELL" },
            { 6, "PASSIVE" }, { 7, "HIDDEN_CLIENTSIDE" }, { 8, "HIDE_IN_COMBAT_LOG" }, { 9, "TARGET_MAINHAND_ITEM" }, { 10, "ON_NEXT_SWING_2" },
            { 11, "UNK11" }, { 12, "DAYTIME_ONLY" }, { 13, "NIGHT_ONLY" }, { 14, "INDOORS_ONLY" }, { 15, "OUTDOORS_ONLY" }, { 16, "NOT_SHAPESHIFT" },
            { 17, "ONLY_STEALTHED" }, { 18, "DONT_AFFECT_SHEATH_STATE" }, { 19, "LEVEL_DAMAGE_CALCULATION" }, { 20, "STOP_ATTACK_TARGET" },
            { 21, "IMPOSSIBLE_DODGE_PARRY_BLOCK" }, { 22, "CAST_TRACK_TARGET" }, { 23, "CASTABLE_WHILE_DEAD" }, { 24, "CASTABLE_WHILE_MOUNTED" },
            { 25, "DISABLED_WHILE_ACTIVE" }, { 26, "NEGATIVE_1" }, { 27, "CASTABLE_WHILE_SITTING" }, { 28, "CANT_USED_IN_COMBAT" },
            { 29, "UNAFFECTED_BY_INVULNERABILITY" }, { 30, "HEARTBEAT_RESIST_CHECK" }, { 31, "CANT_CANCEL" },
        };
        constexpr EnumEntry kMopAttr1[] = {
            { 0, "DISMISS_PET" }, { 1, "DRAIN_ALL_POWER" }, { 2, "CHANNELED_1" }, { 3, "CANT_BE_REDIRECTED" }, { 4, "UNK4" },
            { 5, "NOT_BREAK_STEALTH" }, { 6, "CHANNELED_2" }, { 7, "CANT_BE_REFLECTED" }, { 8, "CANT_TARGET_IN_COMBAT" }, { 9, "MELEE_COMBAT_START" },
            { 10, "NO_THREAT" }, { 11, "UNK11" }, { 12, "IS_PICKPOCKET" }, { 13, "FARSIGHT" }, { 14, "CHANNEL_TRACK_TARGET" },
            { 15, "DISPEL_AURAS_ON_IMMUNITY" }, { 16, "UNAFFECTED_BY_SCHOOL_IMMUNE" }, { 17, "UNAUTOCASTABLE_BY_PET" }, { 18, "UNK18" },
            { 19, "CANT_TARGET_SELF" }, { 20, "REQ_COMBO_POINTS1" }, { 21, "UNK21" }, { 22, "REQ_COMBO_POINTS2" }, { 23, "UNK23" },
            { 24, "IS_FISHING" }, { 25, "UNK25" }, { 26, "UNK26" }, { 27, "UNK27" }, { 28, "DONT_DISPLAY_IN_AURA_BAR" },
            { 29, "CHANNEL_DISPLAY_SPELL_NAME" }, { 30, "ENABLE_AT_DODGE" }, { 31, "UNK31" },
        };
        constexpr EnumEntry kMopAttr2[] = {
            { 0, "CAN_TARGET_DEAD" }, { 1, "UNK1" }, { 2, "CAN_TARGET_NOT_IN_LOS" }, { 3, "UNK3" }, { 4, "DISPLAY_IN_STANCE_BAR" },
            { 5, "AUTOREPEAT_FLAG" }, { 6, "CANT_TARGET_TAPPED" }, { 7, "UNK7" }, { 8, "UNK8" }, { 9, "UNK9" }, { 10, "UNK10" },
            { 11, "HEALTH_FUNNEL" }, { 12, "UNK12" }, { 13, "PRESERVE_ENCHANT_IN_ARENA" }, { 14, "UNK14" }, { 15, "UNK15" }, { 16, "TAME_BEAST" },
            { 17, "NOT_RESET_AUTO_ACTIONS" }, { 18, "REQ_DEAD_PET" }, { 19, "NOT_NEED_SHAPESHIFT" }, { 20, "UNK20" }, { 21, "DAMAGE_REDUCED_SHIELD" },
            { 22, "UNK22" }, { 23, "IS_ARCANE_CONCENTRATION" }, { 24, "UNK24" }, { 25, "UNK25" }, { 26, "UNK26" }, { 27, "UNK27" }, { 28, "UNK28" },
            { 29, "CANT_CRIT" }, { 30, "TRIGGERED_CAN_TRIGGER_PROC" }, { 31, "FOOD_BUFF" },
        };
        constexpr EnumEntry kMopAttr3[] = {
            { 0, "UNK0" }, { 1, "UNK1" }, { 2, "UNK2" }, { 3, "BLOCKABLE_SPELL" }, { 4, "IGNORE_RESURRECTION_TIMER" }, { 5, "UNK5" }, { 6, "UNK6" },
            { 7, "STACK_FOR_DIFF_CASTERS" }, { 8, "ONLY_TARGET_PLAYERS" }, { 9, "TRIGGERED_CAN_TRIGGER_PROC_2" }, { 10, "MAIN_HAND" },
            { 11, "BATTLEGROUND" }, { 12, "ONLY_TARGET_GHOSTS" }, { 13, "UNK13" }, { 14, "IS_HONORLESS_TARGET" }, { 15, "UNK15" },
            { 16, "CANT_TRIGGER_PROC" }, { 17, "NO_INITIAL_AGGRO" }, { 18, "IGNORE_HIT_RESULT" }, { 19, "DISABLE_PROC" }, { 20, "DEATH_PERSISTENT" },
            { 21, "UNK21" }, { 22, "REQ_WAND" }, { 23, "UNK23" }, { 24, "REQ_OFFHAND" }, { 25, "UNK25" }, { 26, "CAN_PROC_WITH_TRIGGERED" },
            { 27, "DRAIN_SOUL" }, { 28, "UNK28" }, { 29, "NO_DONE_BONUS" }, { 30, "DONT_DISPLAY_RANGE" }, { 31, "UNK31" },
        };
        constexpr EnumEntry kMopAttr4[] = {
            { 0, "IGNORE_RESISTANCES" }, { 1, "PROC_ONLY_ON_CASTER" }, { 2, "UNK2" }, { 3, "UNK3" }, { 4, "UNK4" }, { 5, "UNK5" },
            { 6, "NOT_STEALABLE" }, { 7, "TRIGGERED" }, { 8, "FIXED_DAMAGE" }, { 9, "TRIGGER_ACTIVATE" }, { 10, "UNK10" }, { 11, "UNK11" },
            { 12, "UNK12" }, { 13, "UNK13" }, { 14, "DAMAGE_DOESNT_BREAK_AURAS" }, { 15, "UNK15" }, { 16, "NOT_USABLE_IN_ARENA_OR_RATED_BG" },
            { 17, "USABLE_IN_ARENA" }, { 18, "AREA_TARGET_CHAIN" }, { 19, "UNK19" }, { 20, "NOT_CHECK_SELFCAST_POWER" }, { 21, "UNK21" },
            { 22, "UNK22" }, { 23, "UNK23" }, { 24, "UNK24" }, { 25, "IS_PET_SCALING" }, { 26, "CAST_ONLY_IN_OUTLAND" }, { 27, "UNK27" },
            { 28, "UNK28" }, { 29, "UNK29" }, { 30, "UNK30" }, { 31, "UNK31" },
        };
        constexpr EnumEntry kMopAttr5[] = {
            { 0, "UNK0" }, { 1, "NO_REAGENT_WHILE_PREP" }, { 2, "UNK2" }, { 3, "USABLE_WHILE_STUNNED" }, { 4, "UNK4" }, { 5, "SINGLE_TARGET_SPELL" },
            { 6, "UNK6" }, { 7, "UNK7" }, { 8, "UNK8" }, { 9, "START_PERIODIC_AT_APPLY" }, { 10, "HIDE_DURATION" },
            { 11, "ALLOW_TARGET_OF_TARGET_AS_TARGET" }, { 12, "UNK12" }, { 13, "HASTE_AFFECT_DURATION" }, { 14, "UNK14" }, { 15, "UNK15" },
            { 16, "SPECIAL_ITEM_CLASS_CHECK" }, { 17, "USABLE_WHILE_FEARED" }, { 18, "USABLE_WHILE_CONFUSED" }, { 19, "DONT_TURN_DURING_CAST" },
            { 20, "UNK20" }, { 21, "UNK21" }, { 22, "UNK22" }, { 23, "UNK23" }, { 24, "UNK24" }, { 25, "UNK25" }, { 26, "UNK26" },
            { 27, "DONT_SHOW_AURA_IF_SELF_CAST" }, { 28, "DONT_SHOW_AURA_IF_NOT_SELF_CAST" }, { 29, "UNK29" }, { 30, "UNK30" }, { 31, "UNK31" },
        };
        constexpr EnumEntry kMopAttr6[] = {
            { 0, "DONT_DISPLAY_COOLDOWN" }, { 1, "ONLY_IN_ARENA" }, { 2, "IGNORE_CASTER_AURAS" }, { 3, "ASSIST_IGNORE_IMMUNE_FLAG" }, { 4, "UNK4" },
            { 5, "UNK5" }, { 6, "USE_SPELL_CAST_EVENT" }, { 7, "UNK7" }, { 8, "CANT_TARGET_CROWD_CONTROLLED" }, { 9, "UNK9" },
            { 10, "CAN_TARGET_POSSESSED_FRIENDS" }, { 11, "NOT_IN_RAID_INSTANCE" }, { 12, "CASTABLE_WHILE_ON_VEHICLE" },
            { 13, "CAN_TARGET_INVISIBLE" }, { 14, "UNK14" }, { 15, "UNK15" }, { 16, "UNK16" }, { 17, "UNK17" }, { 18, "CAST_BY_CHARMER" },
            { 19, "UNK19" }, { 20, "ONLY_VISIBLE_TO_CASTER" }, { 21, "CLIENT_UI_TARGET_EFFECTS" }, { 22, "UNK22" }, { 23, "UNK23" },
            { 24, "CAN_TARGET_UNTARGETABLE" }, { 25, "UNK25" }, { 26, "UNK26" }, { 27, "UNK27" }, { 28, "UNK28" }, { 29, "NO_DONE_PCT_DAMAGE_MODS" },
            { 30, "UNK30" }, { 31, "IGNORE_CATEGORY_COOLDOWN_MODS" },
        };
        constexpr EnumEntry kMopAttr7[] = {
            { 0, "UNK0" }, { 1, "UNK1" }, { 2, "REACTIVATE_AT_RESURRECT" }, { 3, "IS_CHEAT_SPELL" }, { 4, "UNK4" }, { 5, "SUMMON_TOTEM" },
            { 6, "UNK6" }, { 7, "UNK7" }, { 8, "HORDE_ONLY" }, { 9, "ALLIANCE_ONLY" }, { 10, "DISPEL_CHARGES" }, { 11, "INTERRUPT_ONLY_NONPLAYER" },
            { 12, "UNK12" }, { 13, "UNK13" }, { 14, "UNK14" }, { 15, "UNK15" }, { 16, "UNK16" }, { 17, "UNK17" }, { 18, "HAS_CHARGE_EFFECT" },
            { 19, "ZONE_TELEPORT" }, { 20, "UNK20" }, { 21, "UNK21" }, { 22, "UNK22" }, { 23, "UNK23" }, { 24, "UNK24" }, { 25, "UNK25" },
            { 26, "UNK26" }, { 27, "UNK27" }, { 28, "CONSOLIDATED_RAID_BUFF" }, { 29, "UNK29" }, { 30, "UNK30" }, { 31, "CLIENT_INDICATOR" },
        };
        constexpr EnumEntry kMopAttr8[] = {
            { 0, "CANT_MISS" }, { 1, "UNK1" }, { 2, "UNK2" }, { 3, "UNK3" }, { 4, "UNK4" }, { 5, "UNK5" }, { 6, "UNK6" }, { 7, "UNK7" },
            { 8, "AFFECT_PARTY_AND_RAID" }, { 9, "DONT_RESET_PERIODIC_TIMER" }, { 10, "NAME_CHANGED_DURING_TRANSFORM" }, { 11, "UNK11" },
            { 12, "AURA_SEND_AMOUNT" }, { 13, "UNK13" }, { 14, "UNK14" }, { 15, "WATER_MOUNT" }, { 16, "UNK16" }, { 17, "UNK17" },
            { 18, "REMEMBER_SPELLS" }, { 19, "USE_COMBO_POINTS_ON_ANY_TARGET" }, { 20, "ARMOR_SPECIALIZATION" }, { 21, "UNK21" }, { 22, "UNK22" },
            { 23, "COMBAT_RESURECTION_LIMIT" }, { 24, "HEALING_SPELL" }, { 25, "UNK25" }, { 26, "RAID_MARKER" }, { 27, "UNK27" },
            { 28, "NOT_IN_BG_OR_ARENA" }, { 29, "MASTERY_SPECIALIZATION" }, { 30, "UNK30" }, { 31, "ATTACK_IGNORE_IMMUNE_TO_PC_FLAG" },
        };
        constexpr EnumEntry kMopAttr9[] = {
            { 0, "UNK0" }, { 1, "UNK1" }, { 2, "RESTRICTED_FLIGHT_AREA" }, { 3, "UNK3" }, { 4, "SPECIAL_DELAY_CALCULATION" },
            { 5, "SUMMON_PLAYER_TOTEM" }, { 6, "UNK6" }, { 7, "UNK7" }, { 8, "AIMED_SHOT" }, { 9, "NOT_USABLE_IN_ARENA" }, { 10, "UNK10" },
            { 11, "UNK11" }, { 12, "UNK12" }, { 13, "SLAM" }, { 14, "USABLE_IN_RATED_BATTLEGROUNDS" }, { 15, "UNK15" }, { 16, "UNK16" },
            { 17, "BY_DEFAULT_AUTOCAST_OFF" }, { 18, "UNK18" }, { 19, "UNK19" }, { 20, "UNK20" }, { 21, "UNK21" }, { 22, "UNK22" }, { 23, "UNK23" },
            { 24, "UNK24" }, { 25, "UNK25" }, { 26, "UNK26" }, { 27, "UNK27" }, { 28, "UNK28" }, { 29, "UNK29" }, { 30, "UNK30" }, { 31, "UNK31" },
        };
        constexpr EnumEntry kMopAttr10[] = {
            { 0, "UNK0" }, { 1, "UNK1" }, { 2, "UNK2" }, { 3, "UNK3" }, { 4, "WATER_SPOUT" }, { 5, "UNK5" }, { 6, "UNK6" }, { 7, "TELEPORT_PLAYER" },
            { 8, "UNK8" }, { 9, "UNK9" }, { 10, "UNK10" }, { 11, "HERB_GATHERING_MINING" }, { 12, "UNK12" }, { 13, "UNK13" }, { 14, "UNK14" },
            { 15, "UNK15" }, { 16, "UNK16" }, { 17, "UNK17" }, { 18, "UNK18" }, { 19, "UNK19" }, { 20, "UNK20" }, { 21, "UNK21" }, { 22, "UNK22" },
            { 23, "UNK23" }, { 24, "UNK24" }, { 25, "UNK25" }, { 26, "UNK26" }, { 27, "UNK27" }, { 28, "UNK28" }, { 29, "UNK29" }, { 30, "UNK30" },
            { 31, "UNK31" },
        };
        constexpr EnumEntry kMopProcFlags[] = {
            { 0, "KILLED" }, { 1, "KILL" }, { 2, "DONE_MELEE_AUTO_ATTACK" }, { 3, "TAKEN_MELEE_AUTO_ATTACK" }, { 4, "DONE_SPELL_MELEE_DMG_CLASS" },
            { 5, "TAKEN_SPELL_MELEE_DMG_CLASS" }, { 6, "DONE_RANGED_AUTO_ATTACK" }, { 7, "TAKEN_RANGED_AUTO_ATTACK" },
            { 8, "DONE_SPELL_RANGED_DMG_CLASS" }, { 9, "TAKEN_SPELL_RANGED_DMG_CLASS" }, { 10, "DONE_SPELL_NONE_DMG_CLASS_POS" },
            { 11, "TAKEN_SPELL_NONE_DMG_CLASS_POS" }, { 12, "DONE_SPELL_NONE_DMG_CLASS_NEG" }, { 13, "TAKEN_SPELL_NONE_DMG_CLASS_NEG" },
            { 14, "DONE_SPELL_MAGIC_DMG_CLASS_POS" }, { 15, "TAKEN_SPELL_MAGIC_DMG_CLASS_POS" }, { 16, "DONE_SPELL_MAGIC_DMG_CLASS_NEG" },
            { 17, "TAKEN_SPELL_MAGIC_DMG_CLASS_NEG" }, { 18, "DONE_PERIODIC" }, { 19, "TAKEN_PERIODIC" }, { 20, "TAKEN_DAMAGE" },
            { 21, "DONE_TRAP_ACTIVATION" }, { 22, "DONE_MAINHAND_ATTACK" }, { 23, "DONE_OFFHAND_ATTACK" }, { 24, "DEATH" },
        };
        constexpr EnumEntry kMopSchoolMask[] = {
            { 0, "NORMAL" }, { 1, "HOLY" }, { 2, "FIRE" }, { 3, "NATURE" }, { 4, "FROST" }, { 5, "SHADOW" }, { 6, "ARCANE" },
        };
        constexpr EnumEntry kMopInterruptFlags[] = {
            { 0, "MOVEMENT" }, { 1, "PUSH_BACK" }, { 2, "UNK3" }, { 3, "INTERRUPT" }, { 4, "ABORT_ON_DMG" },
        };
        constexpr EnumEntry kMopAuraInterruptFlags[] = {
            { 0, "HITBYSPELL" }, { 1, "TAKE_DAMAGE" }, { 2, "CAST" }, { 3, "MOVE" }, { 4, "TURNING" }, { 5, "JUMP" }, { 6, "NOT_MOUNTED" },
            { 7, "NOT_ABOVEWATER" }, { 8, "NOT_UNDERWATER" }, { 9, "NOT_SHEATHED" }, { 10, "TALK" }, { 11, "USE" }, { 12, "MELEE_ATTACK" },
            { 13, "SPELL_ATTACK" }, { 14, "UNK14" }, { 15, "TRANSFORM" }, { 16, "UNK16" }, { 17, "MOUNT" }, { 18, "NOT_SEATED" },
            { 19, "CHANGE_MAP" }, { 20, "IMMUNE_OR_LOST_SELECTION" }, { 21, "UNK21" }, { 22, "TELEPORTED" }, { 23, "ENTER_PVP_COMBAT" },
            { 24, "DIRECT_DAMAGE" }, { 25, "LANDING" },
        };
        constexpr EnumEntry kMopChannelInterruptFlags[] = {
            { 3, "INTERRUPT" }, { 14, "DELAY" },
        };
        constexpr EnumEntry kMopTargetFlags[] = {
            { 0, "UNUSED_1" }, { 1, "UNIT" }, { 2, "UNIT_RAID" }, { 3, "UNIT_PARTY" }, { 4, "ITEM" }, { 5, "SOURCE_LOCATION" },
            { 6, "DEST_LOCATION" }, { 7, "UNIT_ENEMY" }, { 8, "UNIT_ALLY" }, { 9, "CORPSE_ENEMY" }, { 10, "UNIT_DEAD" }, { 11, "GAMEOBJECT" },
            { 12, "TRADE_ITEM" }, { 13, "STRING" }, { 14, "GAMEOBJECT_ITEM" }, { 15, "CORPSE_ALLY" }, { 16, "UNIT_MINIPET" }, { 17, "GLYPH_SLOT" },
            { 18, "DEST_TARGET" }, { 19, "EXTRA_TARGETS" }, { 20, "UNIT_PASSENGER" },
        };
        constexpr EnumEntry kMopClassMask[] = {
            { 0, "WARRIOR" }, { 1, "PALADIN" }, { 2, "HUNTER" }, { 3, "ROGUE" }, { 4, "PRIEST" }, { 5, "DEATH_KNIGHT" }, { 6, "SHAMAN" },
            { 7, "MAGE" }, { 8, "WARLOCK" }, { 9, "MONK" }, { 10, "DRUID" },
        };
        constexpr EnumEntry kMopRaceMask[] = {
            { 0, "HUMAN" }, { 1, "ORC" }, { 2, "DWARF" }, { 3, "NIGHTELF" }, { 4, "UNDEAD_PLAYER" }, { 5, "TAUREN" }, { 6, "GNOME" }, { 7, "TROLL" },
            { 8, "GOBLIN" }, { 9, "BLOODELF" }, { 10, "DRAENEI" }, { 11, "FEL_ORC" }, { 12, "NAGA" }, { 13, "BROKEN" }, { 14, "SKELETON" },
            { 15, "VRYKUL" }, { 16, "TUSKARR" }, { 17, "FOREST_TROLL" }, { 18, "TAUNKA" }, { 19, "NORTHREND_SKELETON" }, { 20, "ICE_TROLL" },
            { 21, "WORGEN" }, { 22, "GILNEAN" }, { 23, "PANDAREN_NEUTRAL" }, { 24, "PANDAREN_ALLIANCE" }, { 25, "PANDAREN_HORDE" },
        };
        constexpr EnumEntry kMopCreatureTypeMask[] = {
            { 0, "BEAST" }, { 1, "DRAGONKIN" }, { 2, "DEMON" }, { 3, "ELEMENTAL" }, { 4, "GIANT" }, { 5, "UNDEAD" }, { 6, "HUMANOID" },
            { 7, "CRITTER" }, { 8, "MECHANICAL" }, { 9, "NOT_SPECIFIED" }, { 10, "TOTEM" }, { 11, "NON_COMBAT_PET" }, { 12, "GAS_CLOUD" },
            { 13, "WILD_PET" }, { 14, "ABERRATION" },
        };
        constexpr EnumEntry kMopStances[] = {
            { 0, "CAT" }, { 1, "TREE" }, { 2, "TRAVEL" }, { 3, "AQUA" }, { 4, "BEAR" }, { 5, "AMBIENT" }, { 6, "GHOUL" }, { 7, "DIREBEAR" },
            { 8, "STEVES_GHOUL" }, { 9, "THARONJA_SKELETON" }, { 10, "TEST_OF_STRENGTH" }, { 11, "BLB_PLAYER" }, { 12, "SHADOW_DANCE" },
            { 13, "CREATUREBEAR" }, { 14, "CREATURECAT" }, { 15, "GHOSTWOLF" }, { 16, "BATTLESTANCE" }, { 17, "DEFENSIVESTANCE" },
            { 18, "BERSERKERSTANCE" }, { 19, "WISE_SERPENT" }, { 20, "ZOMBIE" }, { 21, "METAMORPHOSIS" }, { 22, "STURDY_OX" }, { 23, "FIERCE_TIGER" },
            { 24, "UNDEAD" }, { 25, "MASTER_ANGLER" }, { 26, "FLIGHT_EPIC" }, { 27, "SHADOW" }, { 28, "FLIGHT" }, { 29, "STEALTH" },
            { 30, "MOONKIN" }, { 31, "SPIRITOFREDEMPTION" },
        };

        constexpr EnumSet kMopSets[] = {
            { "effect", false, kMopEffects },
            { "aura", false, kMopAuras },
            { "target", false, kMopTargets },
            { "modOp", false, kMopModOps },
            { "auraState", false, kMopAuraStates },
            { "mechanic", false, kMopMechanics },
            { "school", false, kMopSchools },
            { "power", false, kMopPowers },
            { "dispel", false, kMopDispels },
            { "defense", false, kMopDefense },
            { "prevention", true, kMopPrevention },
            { "family", false, kMopFamilies },
            { "itemClass", false, kMopItemClasses },
            { "weaponSubclass", false, kMopWeaponSubclasses },
            { "armorSubclass", false, kMopArmorSubclasses },
            { "inventoryType", false, kMopInventoryTypes },
            { "itemQuality", false, kMopItemQuality },
            { "itemBonding", false, kMopItemBonding },
            { "itemSpellTrigger", false, kMopItemSpellTrigger },
            { "itemStat", false, kMopItemStats },
            { "attributes", true, kMopAttr0 },
            { "attributesEx", true, kMopAttr1 },
            { "attributesExB", true, kMopAttr2 },
            { "attributesExC", true, kMopAttr3 },
            { "attributesExD", true, kMopAttr4 },
            { "attributesExE", true, kMopAttr5 },
            { "attributesExF", true, kMopAttr6 },
            { "attributesExG", true, kMopAttr7 },
            { "attributesExH", true, kMopAttr8 },
            { "attributesExI", true, kMopAttr9 },
            { "attributesExJ", true, kMopAttr10 },
            { "procTypeMask", true, kMopProcFlags },
            { "schoolMask", true, kMopSchoolMask },
            { "interruptFlags", true, kMopInterruptFlags },
            { "auraInterruptFlags", true, kMopAuraInterruptFlags },
            { "channelInterruptFlags", true, kMopChannelInterruptFlags },
            { "targets", true, kMopTargetFlags },
            { "classMask", true, kMopClassMask },
            { "raceMask", true, kMopRaceMask },
            { "creatureTypeMask", true, kMopCreatureTypeMask },
            { "shapeshiftMask", true, kMopStances },
        };
    }
}
