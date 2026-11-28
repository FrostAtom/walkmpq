// Record layouts of the 3.3.5a (12340) client tables.
// A layout that does not match the file's column count is reported as "(partial)" and falls back to field_N.
namespace mpq
{
    static const std::vector<DbcSchema> kWotlkSchemas = {
        { "Achievement_Criteria", "Achievement_CriteriaRec", {
            { "id", ColType::Int }, { "achievementId", ColType::Int }, { "type", ColType::Int }, { "assetId", ColType::Int }, { "quantity", ColType::Int }, { "startEvent", ColType::Int }, { "startAsset", ColType::Int }, { "failEvent", ColType::Int }, { "failAsset", ColType::Int }, { "description", ColType::LocString }, { "flags", ColType::Int }, { "timerStartEvent", ColType::Int }, { "timerAssetId", ColType::Int }, { "timerTime", ColType::Int }, { "uiOrder", ColType::Int } } },
        { "Achievement", "AchievementRec", {
            { "id", ColType::Int }, { "faction", ColType::Int }, { "instanceId", ColType::Int }, { "supercedes", ColType::Int }, { "title", ColType::LocString }, { "description", ColType::LocString }, { "category", ColType::Int }, { "points", ColType::Int }, { "uiOrder", ColType::Int }, { "flags", ColType::Int }, { "iconId", ColType::Int }, { "reward", ColType::LocString }, { "minimumCriteria", ColType::Int }, { "sharesCriteria", ColType::Int } } },
        { "AnimationData", "AnimationDataRec", {
            { "id", ColType::UInt }, { "name", ColType::String }, { "weaponFlags", ColType::UInt }, { "bodyFlags", ColType::UInt }, { "flags", ColType::UInt }, { "fallback", ColType::UInt }, { "behaviorId", ColType::UInt }, { "behaviorTier", ColType::UInt } } },
        { "BarberShopStyle", "BarberShopStyleRec", {
            { "id", ColType::Int }, { "type", ColType::Int }, { "displayName", ColType::LocString }, { "description", ColType::LocString }, { "costModifier", ColType::Float }, { "race", ColType::Int }, { "sex", ColType::Int }, { "data", ColType::Int } } },
        { "CharacterFacialHairStyles", "CharacterFacialHairStylesRec", {
            { "raceId", ColType::Int }, { "sexId", ColType::Int }, { "variationId", ColType::Int }, { "geoset[0]", ColType::Int }, { "geoset[1]", ColType::Int }, { "geoset[2]", ColType::Int }, { "geoset[3]", ColType::Int }, { "geoset[4]", ColType::Int } } },
        { "CharSections", "CharSectionRec", {
            { "id", ColType::Int }, { "raceId", ColType::Int }, { "sexId", ColType::Int }, { "baseSection", ColType::Int }, { "textureName[0]", ColType::String }, { "textureName[1]", ColType::String }, { "textureName[2]", ColType::String }, { "flags", ColType::Int }, { "variationIndex", ColType::Int }, { "colorIndex", ColType::Int } } },
        { "CharStartOutfit", "CharStartOutfitRec", {
            { "id", ColType::Int }, { "raceId/classId/sexId/outfitId", ColType::Packed }, { "itemId[0]", ColType::Int }, { "itemId[1]", ColType::Int }, { "itemId[2]", ColType::Int }, { "itemId[3]", ColType::Int }, { "itemId[4]", ColType::Int }, { "itemId[5]", ColType::Int }, { "itemId[6]", ColType::Int }, { "itemId[7]", ColType::Int }, { "itemId[8]", ColType::Int }, { "itemId[9]", ColType::Int }, { "itemId[10]", ColType::Int }, { "itemId[11]", ColType::Int }, { "itemId[12]", ColType::Int }, { "itemId[13]", ColType::Int }, { "itemId[14]", ColType::Int }, { "itemId[15]", ColType::Int }, { "itemId[16]", ColType::Int }, { "itemId[17]", ColType::Int }, { "itemId[18]", ColType::Int }, { "itemId[19]", ColType::Int }, { "itemId[20]", ColType::Int }, { "itemId[21]", ColType::Int }, { "itemId[22]", ColType::Int }, { "itemId[23]", ColType::Int }, { "displayItemId[0]", ColType::Int }, { "displayItemId[1]", ColType::Int }, { "displayItemId[2]", ColType::Int }, { "displayItemId[3]", ColType::Int }, { "displayItemId[4]", ColType::Int }, { "displayItemId[5]", ColType::Int }, { "displayItemId[6]", ColType::Int }, { "displayItemId[7]", ColType::Int }, { "displayItemId[8]", ColType::Int }, { "displayItemId[9]", ColType::Int }, { "displayItemId[10]", ColType::Int }, { "displayItemId[11]", ColType::Int }, { "displayItemId[12]", ColType::Int }, { "displayItemId[13]", ColType::Int }, { "displayItemId[14]", ColType::Int }, { "displayItemId[15]", ColType::Int }, { "displayItemId[16]", ColType::Int }, { "displayItemId[17]", ColType::Int }, { "displayItemId[18]", ColType::Int }, { "displayItemId[19]", ColType::Int }, { "displayItemId[20]", ColType::Int }, { "displayItemId[21]", ColType::Int }, { "displayItemId[22]", ColType::Int }, { "displayItemId[23]", ColType::Int }, { "inventoryType[0]", ColType::Int }, { "inventoryType[1]", ColType::Int }, { "inventoryType[2]", ColType::Int }, { "inventoryType[3]", ColType::Int }, { "inventoryType[4]", ColType::Int }, { "inventoryType[5]", ColType::Int }, { "inventoryType[6]", ColType::Int }, { "inventoryType[7]", ColType::Int }, { "inventoryType[8]", ColType::Int }, { "inventoryType[9]", ColType::Int }, { "inventoryType[10]", ColType::Int }, { "inventoryType[11]", ColType::Int }, { "inventoryType[12]", ColType::Int }, { "inventoryType[13]", ColType::Int }, { "inventoryType[14]", ColType::Int }, { "inventoryType[15]", ColType::Int }, { "inventoryType[16]", ColType::Int }, { "inventoryType[17]", ColType::Int }, { "inventoryType[18]", ColType::Int }, { "inventoryType[19]", ColType::Int }, { "inventoryType[20]", ColType::Int }, { "inventoryType[21]", ColType::Int }, { "inventoryType[22]", ColType::Int }, { "inventoryType[23]", ColType::Int } } },
        { "ChrClasses", "ChrClassesRec", {
            { "id", ColType::Int }, { "damageBonusStat", ColType::Int }, { "displayPower", ColType::Int }, { "petNameToken", ColType::String }, { "name", ColType::LocString }, { "nameFemale", ColType::LocString }, { "nameMale", ColType::LocString }, { "fileName", ColType::String }, { "spellClassSet", ColType::Int }, { "flags", ColType::Int }, { "cinematicSequenceId", ColType::Int }, { "requiredExpansion", ColType::Int } } },
        { "ChrRaces", "ChrRacesRec", {
            { "id", ColType::Int }, { "flags", ColType::Int }, { "factionId", ColType::Int }, { "explorationSoundId", ColType::Int }, { "maleDisplayId", ColType::Int }, { "femaleDisplayId", ColType::Int }, { "clientPrefix", ColType::String }, { "baseLanguage", ColType::Int }, { "creatureType", ColType::Int }, { "resSicknessSpellId", ColType::Int }, { "splashSoundId", ColType::Int }, { "clientFileString", ColType::String }, { "cinematicSequenceId", ColType::Int }, { "alliance", ColType::Int }, { "name", ColType::LocString }, { "nameFemale", ColType::LocString }, { "nameMale", ColType::LocString }, { "facialHairCustomization[0]", ColType::String }, { "facialHairCustomization[1]", ColType::String }, { "hairCustomization", ColType::String }, { "requiredExpansion", ColType::Int } } },
        { "CreatureDisplayInfoExtra", "CreatureDisplayInfoExtraRec", {
            { "id", ColType::Int }, { "displayRaceId", ColType::Int }, { "displaySexId", ColType::Int }, { "skinId", ColType::Int }, { "faceId", ColType::Int }, { "hairStyleId", ColType::Int }, { "hairColorId", ColType::Int }, { "facialHairId", ColType::Int }, { "npcItemDisplay[0]", ColType::Int }, { "npcItemDisplay[1]", ColType::Int }, { "npcItemDisplay[2]", ColType::Int }, { "npcItemDisplay[3]", ColType::Int }, { "npcItemDisplay[4]", ColType::Int }, { "npcItemDisplay[5]", ColType::Int }, { "npcItemDisplay[6]", ColType::Int }, { "npcItemDisplay[7]", ColType::Int }, { "npcItemDisplay[8]", ColType::Int }, { "npcItemDisplay[9]", ColType::Int }, { "npcItemDisplay[10]", ColType::Int }, { "flags", ColType::Int }, { "bakeName", ColType::String } } },
        { "CreatureDisplayInfo", "CreatureDisplayInfoRec", {
            { "id", ColType::Int }, { "modelId", ColType::Int }, { "soundId", ColType::Int }, { "extendedDisplayInfoId", ColType::Int }, { "creatureModelScale", ColType::Float }, { "creatureModelAlpha", ColType::Int }, { "textureVariation[0]", ColType::String }, { "textureVariation[1]", ColType::String }, { "textureVariation[2]", ColType::String }, { "portraitTextureName", ColType::String }, { "sizeClass", ColType::Int }, { "bloodId", ColType::Int }, { "npcSoundId", ColType::Int }, { "particleColorId", ColType::Int }, { "creatureGeosetData", ColType::Int }, { "objectEffectPackageId", ColType::Int } } },
        { "CreatureFamily", "CreatureFamilyRec", {
            { "id", ColType::Int }, { "minScale", ColType::Float }, { "minScaleLevel", ColType::Int }, { "maxScale", ColType::Float }, { "maxScaleLevel", ColType::Int }, { "skillLine[0]", ColType::Int }, { "skillLine[1]", ColType::Int }, { "petFoodMask", ColType::Int }, { "petTalentType", ColType::Int }, { "categoryEnumId", ColType::Int }, { "name", ColType::LocString }, { "iconFile", ColType::String } } },
        { "CreatureModelData", "CreatureModelDataRec", {
            { "id", ColType::Int }, { "flags", ColType::Int }, { "modelName", ColType::String }, { "sizeClass", ColType::Int }, { "modelScale", ColType::Float }, { "bloodId", ColType::Int }, { "footprintTextureId", ColType::Int }, { "footprintTextureLength", ColType::Float }, { "footprintTextureWidth", ColType::Float }, { "footprintParticleScale", ColType::Float }, { "foleyMaterialId", ColType::Int }, { "footstepShakeSize", ColType::Int }, { "deathThudShakeSize", ColType::Int }, { "soundId", ColType::Int }, { "collisionWidth", ColType::Float }, { "collisionHeight", ColType::Float }, { "mountHeight", ColType::Float }, { "geoBoxMin.x", ColType::Float }, { "geoBoxMin.y", ColType::Float }, { "geoBoxMin.z", ColType::Float }, { "geoBoxMax.x", ColType::Float }, { "geoBoxMax.y", ColType::Float }, { "geoBoxMax.z", ColType::Float }, { "worldEffectScale", ColType::Float }, { "attachedEffectScale", ColType::Float }, { "missileCollisionRadius", ColType::Float }, { "missileCollisionPush", ColType::Float }, { "missileCollisionRaise", ColType::Float } } },
        { "DungeonMap", "DungeonMapRec", {
            { "id", ColType::Int }, { "mapId", ColType::Int }, { "floorIndex", ColType::Int }, { "minX", ColType::Float }, { "maxX", ColType::Float }, { "minY", ColType::Float }, { "maxY", ColType::Float }, { "parentWorldMapId", ColType::Int } } },
        { "Emotes", "EmoteRec", {
            { "id", ColType::Int }, { "emoteSlashCommand", ColType::String }, { "animId", ColType::Int }, { "emoteFlags", ColType::Int }, { "emoteSpecProc", ColType::Int }, { "emoteSpecProcParam", ColType::Int }, { "eventSoundId", ColType::Int } } },
        { "GameObjectDisplayInfo", "GameObjectDisplayInfoRec", {
            { "id", ColType::Int }, { "modelName", ColType::String }, { "sound[0]", ColType::Int }, { "sound[1]", ColType::Int }, { "sound[2]", ColType::Int }, { "sound[3]", ColType::Int }, { "sound[4]", ColType::Int }, { "sound[5]", ColType::Int }, { "sound[6]", ColType::Int }, { "sound[7]", ColType::Int }, { "sound[8]", ColType::Int }, { "sound[9]", ColType::Int }, { "geoBoxMin[0]", ColType::Float }, { "geoBoxMin[1]", ColType::Float }, { "geoBoxMin[2]", ColType::Float }, { "geoBoxMax[0]", ColType::Float }, { "geoBoxMax[1]", ColType::Float }, { "geoBoxMax[2]", ColType::Float }, { "objectEffectPackageId", ColType::Int } } },
        { "GemProperties", "GemPropertiesRec", {
            { "id", ColType::Int }, { "enchantId", ColType::Int }, { "maxCountInv", ColType::Int }, { "maxCountItem", ColType::Int }, { "type", ColType::Int } } },
        { "HelmetGeosetVisData", "HelmetGeosetVisDataRec", {
            { "id", ColType::Int }, { "hideGeoset[0]", ColType::Int }, { "hideGeoset[1]", ColType::Int }, { "hideGeoset[2]", ColType::Int }, { "hideGeoset[3]", ColType::Int }, { "hideGeoset[4]", ColType::Int }, { "hideGeoset[5]", ColType::Int }, { "hideGeoset[6]", ColType::Int } } },
        { "ItemDisplayInfo", "ItemDisplayInfoRec", {
            { "id", ColType::Int }, { "modelName[0]", ColType::String }, { "modelName[1]", ColType::String }, { "modelTexture[0]", ColType::String }, { "modelTexture[1]", ColType::String }, { "inventoryIcon[0]", ColType::String }, { "inventoryIcon[1]", ColType::String }, { "geosetGroup[0]", ColType::UInt }, { "geosetGroup[1]", ColType::UInt }, { "geosetGroup[2]", ColType::UInt }, { "flags", ColType::Int }, { "spellVisualId", ColType::Int }, { "groupSoundIndex", ColType::Int }, { "helmetGeosetVisId[0]", ColType::UInt }, { "helmetGeosetVisId[1]", ColType::UInt }, { "texture[0]", ColType::String }, { "texture[1]", ColType::String }, { "texture[2]", ColType::String }, { "texture[3]", ColType::String }, { "texture[4]", ColType::String }, { "texture[5]", ColType::String }, { "texture[6]", ColType::String }, { "texture[7]", ColType::String }, { "itemVisual", ColType::Int }, { "particleColorId", ColType::Int } } },
        { "Item", "ItemRec", {
            { "id", ColType::Int }, { "classId", ColType::Int }, { "subclassId", ColType::Int }, { "soundOverrideSubclassId", ColType::Int }, { "material", ColType::Int }, { "displayInfoId", ColType::Int }, { "inventoryType", ColType::Int }, { "sheatheType", ColType::Int } } },
        { "ItemVisualEffects", "ItemVisualEffectsRec", {
            { "id", ColType::Int }, { "model", ColType::String } } },
        { "ItemVisuals", "ItemVisualsRec", {
            { "id", ColType::Int }, { "slot[0]", ColType::Int }, { "slot[1]", ColType::Int }, { "slot[2]", ColType::Int }, { "slot[3]", ColType::Int }, { "slot[4]", ColType::Int } } },
        { "LFGDungeonGroup", "LfgDungeonGroupRec", {
            { "id", ColType::Int }, { "name", ColType::LocString }, { "orderIndex", ColType::Int }, { "parentGroupId", ColType::Int }, { "typeId", ColType::Int } } },
        { "LFGDungeons", "LfgDungeonsRec", {
            { "id", ColType::Int }, { "name", ColType::LocString }, { "minlevel", ColType::Int }, { "maxLevel", ColType::Int }, { "targetLevel", ColType::Int }, { "targetLevelMin", ColType::Int }, { "targetLevelMax", ColType::Int }, { "mapId", ColType::Int }, { "difficulty", ColType::Int }, { "flags", ColType::Int }, { "typeId", ColType::Int }, { "faction", ColType::Int }, { "textureFileName", ColType::String }, { "expansionLevel", ColType::Int }, { "orderIndex", ColType::Int }, { "groupId", ColType::Int }, { "description", ColType::LocString } } },
        { "LiquidType", "LiquidTypeRec", {
            { "id", ColType::Int }, { "name", ColType::String }, { "flags", ColType::Int }, { "soundBank", ColType::Int }, { "soundId", ColType::Int }, { "spellId", ColType::Int }, { "maxDarkenDepth", ColType::Float }, { "fogDarkenIntensity", ColType::Float }, { "ambDarkenIntensity", ColType::Float }, { "dirDarkenIntensity", ColType::Float }, { "lightId", ColType::Int }, { "particleScale", ColType::Float }, { "particleMovement", ColType::Int }, { "particleTexSlots", ColType::Int }, { "materialId", ColType::Int }, { "texture[0]", ColType::String }, { "texture[1]", ColType::String }, { "texture[2]", ColType::String }, { "texture[3]", ColType::String }, { "texture[4]", ColType::String }, { "texture[5]", ColType::String }, { "color[0]", ColType::Int }, { "color[1]", ColType::Int }, { "float[0]", ColType::Float }, { "float[1]", ColType::Float }, { "float[2]", ColType::Float }, { "float[3]", ColType::Float }, { "float[4]", ColType::Float }, { "float[5]", ColType::Float }, { "float[6]", ColType::Float }, { "float[7]", ColType::Float }, { "float[8]", ColType::Float }, { "float[9]", ColType::Float }, { "float[10]", ColType::Float }, { "float[11]", ColType::Float }, { "float[12]", ColType::Float }, { "float[13]", ColType::Float }, { "float[14]", ColType::Float }, { "float[15]", ColType::Float }, { "float[16]", ColType::Float }, { "float[17]", ColType::Float }, { "int[0]", ColType::Int }, { "int[1]", ColType::Int }, { "int[2]", ColType::Int }, { "int[3]", ColType::Int } } },
        { "Map", "MapRec", {
            { "id", ColType::Int }, { "directory", ColType::String }, { "instanceType", ColType::Int }, { "flags", ColType::Int }, { "pvp", ColType::Int }, { "mapName", ColType::LocString }, { "areaTableId", ColType::Int }, { "mapDescription0", ColType::LocString }, { "mapDescription1", ColType::LocString }, { "loadingScreenId", ColType::Int }, { "minimapIconScale", ColType::Float }, { "corpseMapId", ColType::Int }, { "corpse[0]", ColType::Float }, { "corpse[1]", ColType::Float }, { "timeOfDayOverride", ColType::Int }, { "expansionId", ColType::Int }, { "raidOffset", ColType::Int }, { "maxPlayers", ColType::Int } } },
        { "PaperDollItemFrame", "PaperDollItemFrameRec", {
            { "itemButtonName", ColType::String }, { "slotIcon", ColType::String }, { "slotNumber", ColType::Int } } },
        { "SkillLine", "SkillLineRec", {
            { "id", ColType::Int }, { "categoryId", ColType::Int }, { "skillCostsId", ColType::Int }, { "displayName", ColType::LocString }, { "description", ColType::LocString }, { "spellIconId", ColType::Int }, { "alternateVerb", ColType::LocString }, { "canLink", ColType::Int } } },
        { "SoundEntries", "SoundEntriesRec", {
            { "id", ColType::Int }, { "soundType", ColType::Int }, { "name", ColType::String }, { "file[0]", ColType::String }, { "file[1]", ColType::String }, { "file[2]", ColType::String }, { "file[3]", ColType::String }, { "file[4]", ColType::String }, { "file[5]", ColType::String }, { "file[6]", ColType::String }, { "file[7]", ColType::String }, { "file[8]", ColType::String }, { "file[9]", ColType::String }, { "freq[0]", ColType::Int }, { "freq[1]", ColType::Int }, { "freq[2]", ColType::Int }, { "freq[3]", ColType::Int }, { "freq[4]", ColType::Int }, { "freq[5]", ColType::Int }, { "freq[6]", ColType::Int }, { "freq[7]", ColType::Int }, { "freq[8]", ColType::Int }, { "freq[9]", ColType::Int }, { "directoryBase", ColType::String }, { "volumeFloat", ColType::Float }, { "flags", ColType::Int }, { "minDistance", ColType::Float }, { "distanceCutoff", ColType::Float }, { "eaxDef", ColType::Int }, { "soundEntriesAdvancedId", ColType::Int } } },
        { "SoundFilterElem", "SoundFilterElemRec", {
            { "id", ColType::Int }, { "soundFilterId", ColType::Int }, { "orderIndex", ColType::Int }, { "filterType", ColType::Int }, { "params[0]", ColType::Float }, { "params[1]", ColType::Float }, { "params[2]", ColType::Float }, { "params[3]", ColType::Float }, { "params[4]", ColType::Float }, { "params[5]", ColType::Float }, { "params[6]", ColType::Float }, { "params[7]", ColType::Float }, { "params[8]", ColType::Float } } },
        { "SoundFilter", "SoundFilterRec", {
            { "id", ColType::Int }, { "name", ColType::String } } },
        { "SpellCastTimes", "SpellCastTimesRec", {
            { "id", ColType::Int }, { "base", ColType::Int }, { "perLevel", ColType::Int }, { "minimum", ColType::Int } } },
        { "SpellDescriptionVariables", "SpellDescriptionVariablesRec", {
            { "id", ColType::Int }, { "variables", ColType::String } } },
        { "SpellDispelType", "SpellDispelTypeRec", {
            { "id", ColType::Int }, { "name", ColType::LocString }, { "mask", ColType::Int }, { "immunityPossible", ColType::Int }, { "internalName", ColType::String } } },
        { "SpellItemEnchantment", "SpellItemEnchantmentRec", {
            { "id", ColType::Int }, { "charges", ColType::Int }, { "effect[0]", ColType::Int }, { "effect[1]", ColType::Int }, { "effect[2]", ColType::Int }, { "effectPointsMin[0]", ColType::Int }, { "effectPointsMin[1]", ColType::Int }, { "effectPointsMin[2]", ColType::Int }, { "effectPointsMax[0]", ColType::Int }, { "effectPointsMax[1]", ColType::Int }, { "effectPointsMax[2]", ColType::Int }, { "effectArg[0]", ColType::Int }, { "effectArg[1]", ColType::Int }, { "effectArg[2]", ColType::Int }, { "name", ColType::LocString }, { "itemVisual", ColType::Int }, { "flags", ColType::Int }, { "srcItemId", ColType::Int }, { "conditionId", ColType::Int }, { "requiredSkillId", ColType::Int }, { "requiredSkillRank", ColType::Int }, { "minLevel", ColType::Int } } },
        { "SpellRange", "SpellRangeRec", {
            { "id", ColType::Int }, { "rangeMin[0]", ColType::Float }, { "rangeMin[1]", ColType::Float }, { "rangeMax[0]", ColType::Float }, { "rangeMax[1]", ColType::Float }, { "flags", ColType::Int }, { "displayName", ColType::LocString }, { "displayNameShort", ColType::LocString } } },
        { "Spell", "SpellRec", {
            { "id", ColType::UInt }, { "category", ColType::UInt }, { "dispelType", ColType::UInt }, { "mechanic", ColType::UInt }, { "attributes", ColType::UInt }, { "attributesEx", ColType::UInt }, { "attributesExB", ColType::UInt }, { "attributesExC", ColType::UInt }, { "attributesExD", ColType::UInt }, { "attributesExE", ColType::UInt }, { "attributesExF", ColType::UInt }, { "attributesExG", ColType::UInt }, { "shapeshiftMask[0]", ColType::UInt }, { "shapeshiftMask[1]", ColType::UInt }, { "shapeshiftExclude[0]", ColType::UInt }, { "shapeshiftExclude[1]", ColType::UInt }, { "targets", ColType::UInt }, { "targetCreatureType", ColType::UInt }, { "requiresSpellFocus", ColType::UInt }, { "facingCasterFlags", ColType::UInt }, { "casterAuraState", ColType::UInt }, { "targetAuraState", ColType::UInt }, { "excludeCasterAuraState", ColType::UInt }, { "excludeTargetAuraState", ColType::UInt }, { "casterAuraSpell", ColType::UInt }, { "targetAuraSpell", ColType::UInt }, { "excludeCasterAuraSpell", ColType::UInt }, { "excludeTargetAuraSpell", ColType::UInt }, { "castingTimeIndex", ColType::UInt }, { "recoveryTime", ColType::UInt }, { "categoryRecoveryTime", ColType::UInt }, { "interruptFlags", ColType::UInt }, { "auraInterruptFlags", ColType::UInt }, { "channelInterruptFlags", ColType::UInt }, { "procTypeMask", ColType::UInt }, { "procChance", ColType::UInt }, { "procCharges", ColType::UInt }, { "maxLevel", ColType::UInt }, { "baseLevel", ColType::UInt }, { "spellLevel", ColType::UInt }, { "durationIndex", ColType::UInt }, { "powerType", ColType::UInt }, { "manaCost", ColType::UInt }, { "manaCostPerLevel", ColType::UInt }, { "manaPerSecond", ColType::UInt }, { "manaPerSecondPerLevel", ColType::UInt }, { "rangeIndex", ColType::UInt }, { "speed", ColType::Float }, { "modalNextSpell", ColType::UInt }, { "cumulativeAura", ColType::UInt }, { "totem[0]", ColType::UInt }, { "totem[1]", ColType::UInt }, { "reagent[0]", ColType::Int }, { "reagent[1]", ColType::Int }, { "reagent[2]", ColType::Int }, { "reagent[3]", ColType::Int }, { "reagent[4]", ColType::Int }, { "reagent[5]", ColType::Int }, { "reagent[6]", ColType::Int }, { "reagent[7]", ColType::Int }, { "reagentCount[0]", ColType::UInt }, { "reagentCount[1]", ColType::UInt }, { "reagentCount[2]", ColType::UInt }, { "reagentCount[3]", ColType::UInt }, { "reagentCount[4]", ColType::UInt }, { "reagentCount[5]", ColType::UInt }, { "reagentCount[6]", ColType::UInt }, { "reagentCount[7]", ColType::UInt }, { "equippedItemClass", ColType::Int }, { "equippedItemSubclass", ColType::Int }, { "equippedItemInvTypes", ColType::Int }, { "effect[0]", ColType::Int }, { "effect[1]", ColType::Int }, { "effect[2]", ColType::Int }, { "effectDieSides[0]", ColType::Int }, { "effectDieSides[1]", ColType::Int }, { "effectDieSides[2]", ColType::Int }, { "effectRealPointsPerLevel[0]", ColType::Float }, { "effectRealPointsPerLevel[1]", ColType::Float }, { "effectRealPointsPerLevel[2]", ColType::Float }, { "effectBasePoints[0]", ColType::Int }, { "effectBasePoints[1]", ColType::Int }, { "effectBasePoints[2]", ColType::Int }, { "effectMechanic[0]", ColType::Int }, { "effectMechanic[1]", ColType::Int }, { "effectMechanic[2]", ColType::Int }, { "implicitTargetA[0]", ColType::UInt }, { "implicitTargetA[1]", ColType::UInt }, { "implicitTargetA[2]", ColType::UInt }, { "implicitTargetB[0]", ColType::UInt }, { "implicitTargetB[1]", ColType::UInt }, { "implicitTargetB[2]", ColType::UInt }, { "effectRadiusIndex[0]", ColType::UInt }, { "effectRadiusIndex[1]", ColType::UInt }, { "effectRadiusIndex[2]", ColType::UInt }, { "effectAura[0]", ColType::UInt }, { "effectAura[1]", ColType::UInt }, { "effectAura[2]", ColType::UInt }, { "effectAuraPeriod[0]", ColType::UInt }, { "effectAuraPeriod[1]", ColType::UInt }, { "effectAuraPeriod[2]", ColType::UInt }, { "effectAmplitude[0]", ColType::Float }, { "effectAmplitude[1]", ColType::Float }, { "effectAmplitude[2]", ColType::Float }, { "effectChainTargets[0]", ColType::UInt }, { "effectChainTargets[1]", ColType::UInt }, { "effectChainTargets[2]", ColType::UInt }, { "effectItemType[0]", ColType::UInt }, { "effectItemType[1]", ColType::UInt }, { "effectItemType[2]", ColType::UInt }, { "effectMiscValue[0]", ColType::Int }, { "effectMiscValue[1]", ColType::Int }, { "effectMiscValue[2]", ColType::Int }, { "effectMiscValueB[0]", ColType::Int }, { "effectMiscValueB[1]", ColType::Int }, { "effectMiscValueB[2]", ColType::Int }, { "effectTriggerSpell[0]", ColType::UInt }, { "effectTriggerSpell[1]", ColType::UInt }, { "effectTriggerSpell[2]", ColType::UInt }, { "effectPointsPerCombo[0]", ColType::Float }, { "effectPointsPerCombo[1]", ColType::Float }, { "effectPointsPerCombo[2]", ColType::Float }, { "effectSpellClassMaskA[0]", ColType::UInt }, { "effectSpellClassMaskA[1]", ColType::UInt }, { "effectSpellClassMaskA[2]", ColType::UInt }, { "effectSpellClassMaskB[0]", ColType::UInt }, { "effectSpellClassMaskB[1]", ColType::UInt }, { "effectSpellClassMaskB[2]", ColType::UInt }, { "effectSpellClassMaskC[0]", ColType::UInt }, { "effectSpellClassMaskC[1]", ColType::UInt }, { "effectSpellClassMaskC[2]", ColType::UInt }, { "spellVisualId[0]", ColType::UInt }, { "spellVisualId[1]", ColType::UInt }, { "spellIconId", ColType::UInt }, { "activeIconId", ColType::UInt }, { "spellPriority", ColType::UInt }, { "name", ColType::LocString }, { "nameSubtext", ColType::LocString }, { "description", ColType::LocString }, { "auraDescription", ColType::LocString }, { "manaCostPct", ColType::UInt }, { "startRecoveryCategory", ColType::UInt }, { "startRecoveryTime", ColType::UInt }, { "maxTargetLevel", ColType::UInt }, { "spellClassSet", ColType::UInt }, { "spellClassMask[0]", ColType::UInt }, { "spellClassMask[1]", ColType::UInt }, { "spellClassMask[2]", ColType::UInt }, { "maxTargets", ColType::UInt }, { "defenseType", ColType::UInt }, { "preventionType", ColType::UInt }, { "stanceBarOrder", ColType::UInt }, { "effectChainAmplitude[0]", ColType::Float }, { "effectChainAmplitude[1]", ColType::Float }, { "effectChainAmplitude[2]", ColType::Float }, { "minFactionId", ColType::UInt }, { "minReputation", ColType::UInt }, { "requiredAuraVision", ColType::UInt }, { "requiredTotemCategoryId[0]", ColType::UInt }, { "requiredTotemCategoryId[1]", ColType::UInt }, { "requiredAreasId", ColType::UInt }, { "schoolMask", ColType::UInt }, { "runeCostId", ColType::UInt }, { "spellMissileId", ColType::UInt }, { "powerDisplayId", ColType::UInt }, { "effectBonusCoefficient[0]", ColType::Float }, { "effectBonusCoefficient[1]", ColType::Float }, { "effectBonusCoefficient[2]", ColType::Float }, { "descriptionVariablesId", ColType::UInt }, { "difficulty", ColType::UInt } } },
        { "SpellVisualEffectName", "SpellVisualEffectNameRec", {
            { "id", ColType::Int }, { "name", ColType::String }, { "fileName", ColType::String }, { "areaEffectSize", ColType::Float }, { "scale", ColType::Float }, { "minAllowedScale", ColType::Float }, { "maxAllowedScale", ColType::Float } } },
        { "SpellVisualKitModelAttach", "SpellVisualKitModelAttachRec", {
            { "id", ColType::Int }, { "parentSpellVisualKitId", ColType::Int }, { "spellVisualEffectNameId", ColType::Int }, { "attachmentId", ColType::Int }, { "offset[0]", ColType::Float }, { "offset[1]", ColType::Float }, { "offset[2]", ColType::Float }, { "yaw", ColType::Float }, { "pitch", ColType::Float }, { "roll", ColType::Float } } },
        { "SpellVisualKit", "SpellVisualKitRec", {
            { "id", ColType::Int }, { "startAnimId", ColType::Int }, { "animId", ColType::Int }, { "headEffect", ColType::Int }, { "chestEffect", ColType::Int }, { "baseEffect", ColType::Int }, { "leftHandEffect", ColType::Int }, { "rightHandEffect", ColType::Int }, { "breathEffect", ColType::Int }, { "leftWeaponEffect", ColType::Int }, { "rightWeaponEffect", ColType::Int }, { "specialEffect[0]", ColType::Int }, { "specialEffect[1]", ColType::Int }, { "specialEffect[2]", ColType::Int }, { "worldEffect", ColType::Int }, { "soundId", ColType::Int }, { "shakeId", ColType::Int }, { "charProc[0]", ColType::Int }, { "charProc[1]", ColType::Int }, { "charProc[2]", ColType::Int }, { "charProc[3]", ColType::Int }, { "charParamZero[0]", ColType::Float }, { "charParamZero[1]", ColType::Float }, { "charParamZero[2]", ColType::Float }, { "charParamZero[3]", ColType::Float }, { "charParamOne[0]", ColType::Float }, { "charParamOne[1]", ColType::Float }, { "charParamOne[2]", ColType::Float }, { "charParamOne[3]", ColType::Float }, { "charParamTwo[0]", ColType::Float }, { "charParamTwo[1]", ColType::Float }, { "charParamTwo[2]", ColType::Float }, { "charParamTwo[3]", ColType::Float }, { "charParamThree[0]", ColType::Float }, { "charParamThree[1]", ColType::Float }, { "charParamThree[2]", ColType::Float }, { "charParamThree[3]", ColType::Float }, { "flags", ColType::Int } } },
        { "SpellVisual", "SpellVisualRec", {
            { "id", ColType::Int }, { "precastKit", ColType::Int }, { "castKit", ColType::Int }, { "impactKit", ColType::Int }, { "stateKit", ColType::Int }, { "stateDoneKit", ColType::Int }, { "channelKit", ColType::Int }, { "hasMissile", ColType::Int }, { "missileModel", ColType::Int }, { "missilePathType", ColType::Int }, { "missileDestinationAttachment", ColType::Int }, { "missileSound", ColType::Int }, { "animEventSoundId", ColType::Int }, { "flags", ColType::Int }, { "casterImpactKit", ColType::Int }, { "targetImpactKit", ColType::Int }, { "missileAttachment", ColType::Int }, { "missileFollowGroundHeight", ColType::Int }, { "missileFollowGroundDropSpeed", ColType::Int }, { "missileFollowGroundApproach", ColType::Int }, { "missileFollowGroundFlags", ColType::Int }, { "missileMotion", ColType::Int }, { "missileTargetingKit", ColType::Int }, { "instantAreaKit", ColType::Int }, { "impactAreaKit", ColType::Int }, { "persistentAreaKit", ColType::Int }, { "missileCastOffset[0]", ColType::Float }, { "missileCastOffset[1]", ColType::Float }, { "missileCastOffset[2]", ColType::Float }, { "missileImpactOffset[0]", ColType::Float }, { "missileImpactOffset[1]", ColType::Float }, { "missileImpactOffset[2]", ColType::Float } } },
        { "Talent", "TalentRec", {
            { "id", ColType::Int }, { "tabId", ColType::Int }, { "tierId", ColType::Int }, { "columnIndex", ColType::Int }, { "spellRank[0]", ColType::Int }, { "spellRank[1]", ColType::Int }, { "spellRank[2]", ColType::Int }, { "spellRank[3]", ColType::Int }, { "spellRank[4]", ColType::Int }, { "spellRank[5]", ColType::Int }, { "spellRank[6]", ColType::Int }, { "spellRank[7]", ColType::Int }, { "spellRank[8]", ColType::Int }, { "prereqTalent[0]", ColType::Int }, { "prereqTalent[1]", ColType::Int }, { "prereqTalent[2]", ColType::Int }, { "prereqRank[0]", ColType::Int }, { "prereqRank[1]", ColType::Int }, { "prereqRank[2]", ColType::Int }, { "flags", ColType::Int }, { "requiredSpellId", ColType::Int }, { "categoryMask[0]", ColType::Int }, { "categoryMask[1]", ColType::Int } } },
        { "TalentTab", "TalentTabRec", {
            { "id", ColType::Int }, { "name", ColType::LocString }, { "spellIconId", ColType::Int }, { "raceMask", ColType::Int }, { "classMask", ColType::Int }, { "categoryEnumId", ColType::Int }, { "orderIndex", ColType::Int }, { "backgroundFile", ColType::String } } },
        { "WorldMapArea", "WorldMapAreaRec", {
            { "id", ColType::Int }, { "mapId", ColType::Int }, { "areaId", ColType::Int }, { "areaName", ColType::String }, { "locLeft", ColType::Float }, { "locRight", ColType::Float }, { "locTop", ColType::Float }, { "locBottom", ColType::Float }, { "displayMapId", ColType::Int }, { "defaultDungeonFloor", ColType::Int }, { "parentWorldMapId", ColType::Int } } },
        { "WorldMapContinent", "WorldMapContinentRec", {
            { "id", ColType::Int }, { "mapId", ColType::Int }, { "leftBoundary", ColType::Int }, { "rightBoundary", ColType::Int }, { "topBoundary", ColType::Int }, { "bottomBoundary", ColType::Int }, { "continentOffset[0]", ColType::Float }, { "continentOffset[1]", ColType::Float }, { "scale", ColType::Float }, { "taxiMin[0]", ColType::Float }, { "taxiMin[1]", ColType::Float }, { "taxiMax[0]", ColType::Float }, { "taxiMax[1]", ColType::Float }, { "worldMapId", ColType::Int } } },
        { "WorldMapTransforms", "WorldMapTransformsRec", {
            { "id", ColType::Int }, { "mapId", ColType::Int }, { "regionMin[0]", ColType::Float }, { "regionMin[1]", ColType::Float }, { "regionMax[0]", ColType::Float }, { "regionMax[1]", ColType::Float }, { "newMapId", ColType::Int }, { "regionOffset[0]", ColType::Float }, { "regionOffset[1]", ColType::Float }, { "newDungeonMapId", ColType::Int } } },
        { "AreaTable", "AreaTableRec", Join({
            Cols({ "id", "continentId", "parentAreaId", "areaBit", "flags", "soundProviderPref", "soundProviderPrefUnderwater",
                   "ambienceId", "zoneMusic", "introSound", "explorationLevel" }),
            Cols({ "areaName" }, { CT::LocString }),
            Cols({ "factionGroupMask" }),
            Array("liquidTypeId", 4),
            Cols({ "minElevation", "ambientMultiplier" }, { CT::Float, CT::Float }),
            Cols({ "lightId" }) }) },
        { "Achievement_Category", "Achievement_CategoryRec",
            Cols({ "id", "parent", "name", "uiOrder" }, { CT::Int, CT::Int, CT::LocString, CT::Int }) },
        { "BattlemasterList", "BattlemasterListRec", Join({
            Cols({ "id" }), Array("mapId", 8), Cols({ "instanceType", "groupsAllowed" }),
            Cols({ "name" }, { CT::LocString }),
            Cols({ "maxGroupSize", "holidayWorldState", "minLevel", "maxLevel" }) }) },
        { "ChatChannels", "ChatChannelsRec",
            Cols({ "id", "flags", "factionGroup", "name", "shortcut" }, { CT::Int, CT::Int, CT::Int, CT::LocString, CT::LocString }) },
        { "CreatureSpellData", "CreatureSpellDataRec", Join({ Cols({ "id" }), Array("spells", 4), Array("availability", 4) }) },
        { "CreatureType", "CreatureTypeRec", Cols({ "id", "name", "flags" }, { CT::Int, CT::LocString, CT::Int }) },
        { "Faction", "FactionRec", Join({
            Cols({ "id", "reputationIndex" }),
            Array("reputationRaceMask", 4), Array("reputationClassMask", 4), Array("reputationBase", 4), Array("reputationFlags", 4),
            Cols({ "parentFactionId" }),
            Array("parentFactionMod", 2, CT::Float), Array("parentFactionCap", 2),
            Cols({ "name", "description" }, { CT::LocString, CT::LocString }) }) },
        { "FactionTemplate", "FactionTemplateRec", Join({
            Cols({ "id", "faction", "flags", "factionGroup", "friendGroup", "enemyGroup" }),
            Array("enemies", 4), Array("friend", 4) }) },
        { "GlyphProperties", "GlyphPropertiesRec", Cols({ "id", "spellId", "glyphSlotFlags", "spellIconId" }) },
        { "GlyphSlot", "GlyphSlotRec", Cols({ "id", "type", "tooltip" }) },
        { "ItemBagFamily", "ItemBagFamilyRec", Cols({ "id", "name" }, { CT::Int, CT::LocString }) },
        { "ItemClass", "ItemClassRec",
            Cols({ "classId", "subClassMapId", "flags", "className" }, { CT::Int, CT::Int, CT::Int, CT::LocString }) },
        { "ItemExtendedCost", "ItemExtendedCostRec", Join({
            Cols({ "id", "honorPoints", "arenaPoints", "arenaBracket" }),
            Array("itemId", 5), Array("itemCount", 5),
            Cols({ "requiredArenaRating", "itemPurchaseGroup" }) }) },
        { "ItemLimitCategory", "ItemLimitCategoryRec",
            Cols({ "id", "name", "quantity", "flags" }, { CT::Int, CT::LocString, CT::Int, CT::Int }) },
        { "ItemRandomProperties", "ItemRandomPropertiesRec", Join({
            Cols({ "id", "name" }, { CT::Int, CT::String }), Array("enchantment", 5),
            Cols({ "nameLang" }, { CT::LocString }) }) },
        { "ItemRandomSuffix", "ItemRandomSuffixRec", Join({
            Cols({ "id", "name", "internalName" }, { CT::Int, CT::LocString, CT::String }),
            Array("enchantment", 5), Array("allocationPct", 5) }) },
        { "ItemSet", "ItemSetRec", Join({
            Cols({ "id", "name" }, { CT::Int, CT::LocString }), Array("itemId", 17),
            Array("setSpellId", 8), Array("setThreshold", 8),
            Cols({ "requiredSkill", "requiredSkillRank" }) }) },
        { "ItemSubClass", "ItemSubClassRec", Join({
            Cols({ "classId", "subClassId", "prerequisiteProficiency", "postrequisiteProficiency", "flags", "displayFlags",
                   "weaponParrySeq", "weaponReadySeq", "weaponAttackSeq", "weaponSwingSize" }),
            Cols({ "displayName", "verboseName" }, { CT::LocString, CT::LocString }) }) },
        { "Lock", "LockRec", Join({ Cols({ "id" }), Array("type", 8), Array("index", 8), Array("skill", 8), Array("action", 8) }) },
        { "MapDifficulty", "MapDifficultyRec", Join({
            Cols({ "id", "mapId", "difficulty" }), Cols({ "message" }, { CT::LocString }),
            Cols({ "raidDuration", "maxPlayers" }), Cols({ "difficultyString" }, { CT::String }) }) },
        { "QuestFactionReward", "QuestFactionRewardRec", Join({ Cols({ "id" }), Array("difficulty", 10) }) },
        { "QuestSort", "QuestSortRec", Cols({ "id", "sortName" }, { CT::Int, CT::LocString }) },
        { "ScalingStatDistribution", "ScalingStatDistributionRec", Join({
            Cols({ "id" }), Array("statId", 10), Array("bonus", 10), Cols({ "maxLevel" }) }) },
        { "SkillLineAbility", "SkillLineAbilityRec", Join({
            Cols({ "id", "skillLine", "spell", "raceMask", "classMask", "excludeRace", "excludeClass", "minSkillLineRank",
                   "supercededBySpell", "acquireMethod", "trivialSkillLineRankHigh", "trivialSkillLineRankLow" }),
            Array("characterPoints", 2) }) },
        { "SkillLineCategory", "SkillLineCategoryRec", Cols({ "id", "name", "sortIndex" }, { CT::Int, CT::LocString, CT::Int }) },
        { "SkillRaceClassInfo", "SkillRaceClassInfoRec",
            Cols({ "id", "skillId", "raceMask", "classMask", "flags", "minLevel", "skillTierId", "skillCostIndex" }) },
        { "SpellCategory", "SpellCategoryRec", Cols({ "id", "flags" }) },
        { "SpellDuration", "SpellDurationRec", Cols({ "id", "duration", "durationPerLevel", "maxDuration" }) },
        { "SpellFocusObject", "SpellFocusObjectRec", Cols({ "id", "name" }, { CT::Int, CT::LocString }) },
        { "SpellIcon", "SpellIconRec", Cols({ "id", "textureFilename" }, { CT::Int, CT::String }) },
        { "SpellMechanic", "SpellMechanicRec", Cols({ "id", "stateName" }, { CT::Int, CT::LocString }) },
        { "SpellRadius", "SpellRadiusRec",
            Cols({ "id", "radius", "radiusPerLevel", "radiusMax" }, { CT::Int, CT::Float, CT::Float, CT::Float }) },
        { "SpellRuneCost", "SpellRuneCostRec", Cols({ "id", "blood", "unholy", "frost", "runicPower" }) },
        { "SpellShapeshiftForm", "SpellShapeshiftFormRec", Join({
            Cols({ "id", "bonusActionBar" }), Cols({ "name" }, { CT::LocString }),
            Cols({ "flags", "creatureType", "attackIconId", "combatRoundTime" }),
            Array("creatureDisplayId", 4), Array("presetSpellId", 8) }) },
        { "TotemCategory", "TotemCategoryRec",
            Cols({ "id", "name", "totemCategoryType", "totemCategoryMask" }, { CT::Int, CT::LocString, CT::Int, CT::Int }) },
        { "WorldSafeLocs", "WorldSafeLocsRec", Join({
            Cols({ "id", "continent" }), Cols({ "loc[0]", "loc[1]", "loc[2]" }, { CT::Float, CT::Float, CT::Float }),
            Cols({ "areaName" }, { CT::LocString }) }) },
        { "AreaGroup", "AreaGroupRec", Join({
            Cols({ "id" }),
            Array("areaId", 6),
            Cols({ "nextAreaId" }) }) },
        { "AreaPOI", "AreaPOIRec", Join({
            Cols({ "id", "importance" }),
            Array("icon", 9),
            Cols({ "factionId" }),
            Cols({ "pos[0]", "pos[1]", "pos[2]" }, { CT::Float, CT::Float, CT::Float }),
            Cols({ "continentId", "flags", "areaId", "name", "description", "worldStateId", "worldMapLink" },
                 { CT::Int, CT::UInt, CT::Int, CT::LocString, CT::LocString }) }) },
        { "AreaTrigger", "AreaTriggerRec", Join({
            Cols({ "id", "continentId" }),
            Cols({ "pos[0]", "pos[1]", "pos[2]", "radius", "boxLength", "boxWidth", "boxHeight", "boxYaw" },
                 { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) }) },
        { "WMOAreaTable", "WMOAreaTableRec", Cols({
            "id", "wmoId", "nameSetId", "wmoGroupId", "soundProviderPref", "soundProviderPrefUnderwater", "ambienceId", "zoneMusic", "introSound", "flags", "areaTableId", "areaName" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::UInt, CT::Int, CT::LocString }) },
        { "WorldMapOverlay", "WorldMapOverlayRec", Join({
            Cols({ "id", "mapAreaId" }),
            Array("areaId", 4),
            Cols({ "mapPointX", "mapPointY", "textureName", "textureWidth", "textureHeight", "offsetX", "offsetY", "hitRectTop", "hitRectLeft", "hitRectBottom", "hitRectRight" },
                 { CT::Int, CT::Int, CT::String }) }) },
        { "WorldStateUI", "WorldStateUIRec", Join({
            Cols({ "id", "mapId", "areaId", "phaseShift", "icon", "string", "tooltip", "stateVariable", "type", "dynamicIcon", "dynamicTooltip", "extendedUI" },
                 { CT::Int, CT::Int, CT::Int, CT::UInt, CT::String, CT::LocString, CT::LocString, CT::Int, CT::Int, CT::String, CT::LocString, CT::String }),
            Array("extendedUIStateVariable", 3) }) },
        { "WorldStateZoneSounds", "WorldStateZoneSoundsRec", Cols({
            "worldStateId", "worldStateValue", "areaId", "wmoAreaId", "zoneIntroMusicId", "zoneMusicId", "soundAmbienceId", "soundProviderPreferencesId" }) },
        { "DungeonEncounter", "DungeonEncounterRec", Cols({
            "id", "mapId", "difficulty", "orderIndex", "bit", "name", "spellIconId" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::LocString, CT::Int }) },
        { "DungeonMapChunk", "DungeonMapChunkRec", Cols({
            "id", "mapId", "wmoGroupId", "dungeonMapId", "minZ" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Float }) },
        { "LoadingScreens", "LoadingScreensRec", Cols({
            "id", "name", "fileName", "hasWideScreen" },
            { CT::Int, CT::String, CT::String, CT::Int }) },
        { "LoadingScreenTaxiSplines", "LoadingScreenTaxiSplinesRec", Join({
            Cols({ "id", "pathId" }),
            Array("locX", 8, CT::Float),
            Array("locY", 8, CT::Float),
            Cols({ "legIndex" }) }) },
        { "TaxiNodes", "TaxiNodesRec", Join({
            Cols({ "id", "continentId" }),
            Cols({ "pos[0]", "pos[1]", "pos[2]" }, { CT::Float, CT::Float, CT::Float }),
            Cols({ "name" }, { CT::LocString }),
            Array("mountCreatureId", 2) }) },
        { "TaxiPath", "TaxiPathRec", Cols({ "id", "fromTaxiNode", "toTaxiNode", "cost" }) },
        { "TaxiPathNode", "TaxiPathNodeRec", Cols({
            "id", "pathId", "nodeIndex", "continentId", "loc[0]", "loc[1]", "loc[2]", "flags", "delay", "arrivalEventId", "departureEventId" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Float, CT::Float, CT::Float, CT::UInt, CT::Int, CT::Int, CT::Int }) },
        { "TransportAnimation", "TransportAnimationRec", Join({
            Cols({ "id", "transportId", "timeIndex" }),
            Array("pos", 3, CT::Float),
            Cols({ "sequenceId" }) }) },
        { "TransportPhysics", "TransportPhysicsRec", Cols({
            "id", "waveAmp", "waveTimeScale", "rollAmp", "rollTimeScale", "pitchAmp", "pitchTimeScale", "maxBank", "maxBankTurnSpeed", "speedDampThresh", "speedDamp" },
            { CT::Int, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) },
        { "TransportRotation", "TransportRotationRec", Join({
            Cols({ "id", "gameObjectsId", "timeIndex" }),
            Array("rot", 4, CT::Float) }) },
        { "PvpDifficulty", "PvpDifficultyRec", Cols({ "id", "mapId", "rangeIndex", "minLevel", "maxLevel", "difficulty" }) },
        { "LFGDungeonExpansion", "LFGDungeonExpansionRec", Cols({
            "id", "lfgId", "expansionLevel", "randomId", "hardLevelMin", "hardLevelMax", "targetLevelMin", "targetLevelMax" }) },
        { "TeamContributionPoints", "TeamContributionPointsRec", Cols({ "id", "data" }, { CT::Int, CT::Float }) },
        { "Light", "LightRec", Join({
            Cols({ "id", "continentId" }),
            Cols({ "gameCoords[0]", "gameCoords[1]", "gameCoords[2]", "gameFalloffStart", "gameFalloffEnd" }, { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }),
            Array("lightParamsId", 8) }) },
        { "LightFloatBand", "LightFloatBandRec", Join({
            Cols({ "id", "num" }),
            Array("time", 16),
            Array("data", 16, CT::Float) }) },
        { "LightIntBand", "LightIntBandRec", Join({
            Cols({ "id", "num" }),
            Array("time", 16),
            Array("data", 16) }) },
        { "LightParams", "LightParamsRec", Cols({
            "id", "highlightSky", "lightSkyboxId", "cloudTypeId", "glow", "waterShallowAlpha", "waterDeepAlpha", "oceanShallowAlpha", "oceanDeepAlpha" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) },
        { "LightSkybox", "LightSkyboxRec", Cols({ "id", "name", "flags" }, { CT::Int, CT::String, CT::UInt }) },
        { "LiquidMaterial", "LiquidMaterialRec", Cols({ "id", "lvf", "flags" }, { CT::Int, CT::Int, CT::UInt }) },
        { "Weather", "WeatherRec", Join({
            Cols({ "id", "ambienceId", "effectType" }),
            Cols({ "transitionSkyBox" }, { CT::Float }),
            Array("effectColor", 3, CT::Float),
            Cols({ "effectTexture" }, { CT::String }) }) },
        { "TerrainType", "TerrainTypeRec", Cols({ "terrainId", "terrainDesc", "footstepSprayRun", "footstepSprayWalk", "soundId", "flags" },
            { CT::Int, CT::String, CT::Int, CT::Int, CT::Int, CT::UInt }) },
        { "TerrainTypeSounds", "TerrainTypeSoundsRec", Cols({ "id" }) },
        { "GroundEffectDoodad", "GroundEffectDoodadRec", Cols({ "id", "doodadPath", "flags" }, { CT::Int, CT::String, CT::UInt }) },
        { "GroundEffectTexture", "GroundEffectTextureRec", Join({
            Cols({ "id" }),
            Array("doodadId", 4),
            Array("doodadWeight", 4),
            Cols({ "density", "sound" }) }) },
        { "ZoneIntroMusicTable", "ZoneIntroMusicTableRec", Cols({ "id", "name", "soundId", "priority", "minDelayMinutes" }, { CT::Int, CT::String }) },
        { "ZoneMusic", "ZoneMusicRec", Join({
            Cols({ "id", "setName" }, { CT::Int, CT::String }),
            Array("silenceIntervalMin", 2),
            Array("silenceIntervalMax", 2),
            Array("sounds", 2) }) },
        { "SoundAmbience", "SoundAmbienceRec", Join({
            Cols({ "id" }),
            Array("ambienceId", 2) }) },
        { "SoundEmitters", "SoundEmittersRec", Join({
            Cols({ "id" }),
            Cols({ "position[0]", "position[1]", "position[2]" }, { CT::Float, CT::Float, CT::Float }),
            Array("direction", 3, CT::Float),
            Cols({ "soundEntriesId", "mapId", "name" }, { CT::Int, CT::Int, CT::String }) }) },
        { "SoundEntriesAdvanced", "SoundEntriesAdvancedRec", Cols({
            "id", "soundEntryId", "innerRadius2D", "timeA", "timeB", "timeC", "timeD", "randomOffsetRange", "usage", "timeIntervalMin", "timeIntervalMax", "volumeSliderCategory",
            "duckToSFX", "duckToMusic", "duckToAmbience", "innerRadiusOfInfluence", "outerRadiusOfInfluence", "timeToDuck", "timeToUnduck", "insideAngle", "outsideAngle", "outsideVolume", "outerRadius2D", "name" },
            { CT::Int, CT::Int, CT::Float, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int,
              CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Int, CT::Int, CT::Float, CT::Float, CT::Float, CT::Float, CT::String }) },
        { "SoundProviderPreferences", "SoundProviderPreferencesRec", Cols({
            "id", "description", "flags", "eaxEnvironmentSelection", "eaxDecayTime", "eax2EnvironmentSize", "eax2EnvironmentDiffusion", "eax2Room", "eax2RoomHF",
            "eax2DecayHFRatio", "eax2Reflections", "eax2ReflectionsDelay", "eax2Reverb", "eax2ReverbDelay", "eax2RoomRolloff", "eax2AirAbsorption",
            "eax3RoomLF", "eax3DecayLFRatio", "eax3EchoTime", "eax3EchoDepth", "eax3ModulationTime", "eax3ModulationDepth", "eax3HFReference", "eax3LFReference" },
            { CT::Int, CT::String, CT::UInt, CT::Int, CT::Float, CT::Float, CT::Float, CT::Int, CT::Int,
              CT::Float, CT::Int, CT::Float, CT::Int, CT::Float, CT::Float, CT::Float,
              CT::Int, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) },
        { "SoundSamplePreferences", "SoundSamplePreferencesRec", Cols({
            "id", "eax2SampleDirect", "eax2SampleDirectHF", "eax2SampleRoom", "eax2SampleRoomHF", "eax2SampleObstruction", "eax2SampleObstructionLFRatio", "eax2SampleOcclusion",
            "eax2SampleOcclusionLFRatio", "eax2SampleOcclusionRoomRatio", "eax2SampleRoomRolloff", "eax2SampleAirAbsorption", "eax2SampleOutsideVolumeHF",
            "eax3SampleOcclusionDirectRatio", "eax3SampleExclusion", "eax3SampleExclusionLFRatio", "eax3SampleDopplerFactor" },
            { CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Float, CT::Int, CT::Float, CT::Float, CT::Int, CT::Float, CT::Int, CT::Float, CT::Float, CT::Float, CT::Int }) },
        { "SoundWaterType", "SoundWaterTypeRec", Cols({ "id", "soundType", "soundSubtype", "soundId" }) },
        { "WorldChunkSounds", "WorldChunkSoundsRec", Cols({
            "mapId", "chunkX", "chunkY", "subchunkX", "subchunkY", "zoneIntroMusicId", "zoneMusicId", "soundAmbienceId", "soundProviderPreferencesId" }) },
        { "AttackAnimKits", "AttackAnimKitsRec", Cols({ "id", "itemSubclassId", "animTypeId", "animFrequency", "whichHand" }) },
        { "AttackAnimTypes", "AttackAnimTypesRec", Cols({ "id", "animName" }, { CT::Int, CT::String }) },
        { "CameraShakes", "CameraShakesRec", Join({
            Cols({ "id", "shakeType", "direction" }),
            Cols({ "amplitude", "frequency", "duration", "phase", "coefficient" }, { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) }) },
        { "DeathThudLookups", "DeathThudLookupsRec", Cols({ "id", "sizeClass", "terrainTypeSoundId", "soundEntryId", "soundEntryIdWater" }) },
        { "FootprintTextures", "FootprintTexturesRec", Cols({ "id", "footstepFilename" }, { CT::Int, CT::String }) },
        { "FootstepTerrainLookup", "FootstepTerrainLookupRec", Cols({ "id", "creatureFootstepId", "terrainSoundId", "soundId", "soundIdSplash" }) },
        { "ItemGroupSounds", "ItemGroupSoundsRec", Join({ Cols({ "id" }), Array("sound", 4) }) },
        { "NPCSounds", "NPCSoundsRec", Join({ Cols({ "id" }), Array("soundId", 4) }) },
        { "SheatheSoundLookups", "SheatheSoundLookupsRec", Cols({ "id", "classId", "subclassId", "material", "checkMaterial", "sheatheSound", "unsheatheSound" }) },
        { "UISoundLookups", "UISoundLookupsRec", Cols({ "id", "soundId", "soundName" }, { CT::Int, CT::Int, CT::String }) },
        { "VocalUISounds", "VocalUISoundsRec", Join({ Cols({ "id", "vocalUIEnum", "raceId" }), Array("normalSoundId", 2), Array("pissedSoundId", 2) }) },
        { "WeaponImpactSounds", "WeaponImpactSoundsRec", Join({ Cols({ "id", "weaponSubClassId", "parrySoundType" }), Array("impactSoundId", 10), Array("critImpactSoundId", 10) }) },
        { "WeaponSwingSounds2", "WeaponSwingSounds2Rec", Cols({ "id", "swingType", "crit", "soundId" }) },
        { "UnitBlood", "UnitBloodRec", Join({
            Cols({ "id" }), Array("combatBloodSpurtFront", 2), Array("combatBloodSpurtBack", 2),
            Array("groundBlood", 5, CT::String) }) },
        { "UnitBloodLevels", "UnitBloodLevelsRec", Join({ Cols({ "id" }), Array("violenceLevel", 3) }) },
        { "CreatureMovementInfo", "CreatureMovementInfoRec", Cols({ "id", "smoothFacingChaseRate" }, { CT::Int, CT::Float }) },
        { "CreatureSoundData", "CreatureSoundDataRec", Join({
            Cols({ "id", "soundExertionId", "soundExertionCriticalId", "soundInjuryId", "soundInjuryCriticalId", "soundInjuryCrushingBlowId",
                   "soundDeathId", "soundStunId", "soundStandId", "soundFootstepId", "soundAggroId", "soundWingFlapId", "soundWingGlideId", "soundAlertId" }),
            Array("soundFidget", 5), Array("customAttack", 4),
            Cols({ "npcSoundId", "loopSoundId", "creatureImpactType", "soundJumpStartId", "soundJumpEndId", "soundPetAttackId", "soundPetOrderId", "soundPetDismissId" }),
            Cols({ "fidgetDelaySecondsMin", "fidgetDelaySecondsMax" }, { CT::Float, CT::Float }),
            Cols({ "birthSoundId", "spellCastDirectedSoundId", "submergeSoundId", "submergedSoundId", "creatureSoundDataIdPet" }) }) },
        { "DanceMoves", "DanceMovesRec", Join({
            Cols({ "id", "type", "param", "fallback", "raceMask" }, { CT::Int, CT::Int, CT::Int, CT::Int, CT::UInt }),
            Cols({ "internalName", "name" }, { CT::String, CT::LocString }),
            Cols({ "lockId" }) }) },
        { "EmotesText", "EmotesTextRec", Join({ Cols({ "id", "name", "emoteId" }, { CT::Int, CT::String, CT::Int }), Array("emoteText", 16) }) },
        { "EmotesTextData", "EmotesTextDataRec", Cols({ "id", "text" }, { CT::Int, CT::LocString }) },
        { "EmotesTextSound", "EmotesTextSoundRec", Cols({ "id", "emotesTextId", "raceId", "sexId", "soundId" }) },
        { "CharBaseInfo", "CharBaseInfoRec", Cols({ "raceId", "classId" }, { CT::Byte, CT::Byte }) },
        { "CharHairGeosets", "CharHairGeosetsRec", Cols({ "id", "raceId", "sexId", "variationId", "geosetId", "showscalp" }) },
        { "CharHairTextures", "CharHairTexturesRec", Cols({
            "id", "raceId", "sexId", "isFacial", "variationMask", "hairTextureIndex", "lowerTextureIndex", "upperTextureIndex" }) },
        { "CharTitles", "CharTitlesRec", Join({
            Cols({ "id", "conditionId" }),
            Cols({ "name", "nameFemale" }, { CT::LocString, CT::LocString }),
            Cols({ "maskId" }) }) },
        { "CharVariations", "CharVariationsRec", Join({
            Cols({ "raceId", "sexId" }), Array("textureHoldLayer", 4) }) },
        { "CinematicCamera", "CinematicCameraRec", Join({
            Cols({ "id", "model", "soundId" }, { CT::Int, CT::String, CT::Int }),
            Cols({ "origin[0]", "origin[1]", "origin[2]", "originFacing" }, { CT::Float, CT::Float, CT::Float, CT::Float }) }) },
        { "CinematicSequences", "CinematicSequencesRec", Join({
            Cols({ "id", "soundId" }), Array("camera", 8) }) },
        { "DestructibleModelData", "DestructibleModelDataRec", Cols({
            "id", "state0ImpactEffectDoodadSet", "state0AmbientDoodadSet",
            "state1Wmo", "state1DestructionDoodadSet", "state1ImpactEffectDoodadSet", "state1AmbientDoodadSet",
            "state2Wmo", "state2DestructionDoodadSet", "state2ImpactEffectDoodadSet", "state2AmbientDoodadSet",
            "state3Wmo", "state3InitDoodadSet", "state3AmbientDoodadSet",
            "ejectDirection", "repairGroundFx", "doNotHighlight", "healEffect", "healEffectSpeed" }) },
        { "GameObjectArtKit", "GameObjectArtKitRec", Join({
            Cols({ "id" }), Array("textureVariation", 3, CT::String), Array("attachModel", 4, CT::String) }) },
        { "Material", "MaterialRec", Cols({ "id", "flags", "foleySoundId", "sheatheSoundId", "unsheatheSoundId" }, { CT::Int, CT::UInt }) },
        { "Movie", "MovieRec", Cols({ "id", "filename", "volume" }, { CT::Int, CT::String, CT::Int }) },
        { "MovieFileData", "MovieFileDataRec", Cols({ "id", "resolution" }) },
        { "MovieVariation", "MovieVariationRec", Cols({ "id", "movieId", "fileDataId" }) },
        { "ObjectEffect", "ObjectEffectRec", Join({
            Cols({ "id", "name", "objectEffectGroupId", "triggerType", "eventType", "effectRecType", "effectRecId", "attachment" },
                 { CT::Int, CT::String }),
            Cols({ "offset[0]", "offset[1]", "offset[2]" }, { CT::Float, CT::Float, CT::Float }),
            Cols({ "objectEffectModifierId" }) }) },
        { "ObjectEffectGroup", "ObjectEffectGroupRec", Cols({ "id", "name" }, { CT::Int, CT::String }) },
        { "ObjectEffectModifier", "ObjectEffectModifierRec", Join({
            Cols({ "id", "inputType", "mapType", "outputType" }), Array("param", 4, CT::Float) }) },
        { "ObjectEffectPackage", "ObjectEffectPackageRec", Cols({ "id", "name" }, { CT::Int, CT::String }) },
        { "ObjectEffectPackageElem", "ObjectEffectPackageElemRec", Cols({ "id", "objectEffectPackageId", "objectEffectGroupId", "stateType" }) },
        { "ParticleColor", "ParticleColorRec", Join({
            Cols({ "id" }), Array("start", 3, CT::UInt), Array("mid", 3, CT::UInt), Array("end", 3, CT::UInt) }) },
        { "ScreenEffect", "ScreenEffectRec", Join({
            Cols({ "id", "name", "effect" }, { CT::Int, CT::String, CT::Int }),
            Array("param", 4),
            Cols({ "lightParamsId", "soundAmbienceId", "zoneMusicId" }) }) },
        { "OverrideSpellData", "OverrideSpellDataRec", Join({
            Cols({ "id" }),
            Array("spells", 10),
            Cols({ "flags" }, { CT::UInt }) }) },
        { "SpellChainEffects", "SpellChainEffectsRec", Cols({
            "id", "avgSegLen", "width", "noiseScale", "texCoordScale", "segDuration", "segDelay", "texture",
            "flags", "jointCount", "jointOffsetRadius", "jointsPerMinorJoint", "minorJointsPerMajorJoint", "minorJointScale", "majorJointScale",
            "jointMoveSpeed", "jointSmoothness", "minDurationBetweenJointJumps", "maxDurationBetweenJointJumps",
            "waveHeight", "waveFreq", "waveSpeed", "minWaveAngle", "maxWaveAngle", "minWaveSpin", "maxWaveSpin",
            "arcHeight", "minArcAngle", "maxArcAngle", "minArcSpin", "maxArcSpin", "delayBetweenEffects",
            "minFlickerOnDuration", "maxFlickerOnDuration", "minFlickerOffDuration", "maxFlickerOffDuration",
            "pulseSpeed", "pulseOnLength", "pulseFadeLength",
            "alpha", "red", "green", "blue", "blendMode",   // bytes at file offsets 156..160
            "combo", "renderLayer", "textureLength", "wavePhase" },
            { CT::Int, CT::Float, CT::Float, CT::Float, CT::Float, CT::Int, CT::Int, CT::String,
              CT::UInt, CT::Int, CT::Float, CT::Int, CT::Int, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float,
              CT::Byte, CT::Byte, CT::Byte, CT::Byte, CT::Byte,
              CT::String, CT::Int, CT::Float, CT::Float }) },
        { "SpellDifficulty", "SpellDifficultyRec", Join({
            Cols({ "id" }),
            Array("difficultySpellId", 4) }) },
        { "SpellEffectCameraShakes", "SpellEffectCameraShakesRec", Join({
            Cols({ "id" }),
            Array("cameraShake", 3) }) },
        { "SpellItemEnchantmentCondition", "SpellItemEnchantmentConditionRec", Join({
            Cols({ "id" }),
            Array("ltOperandType", 5, CT::Byte),
            Array("ltOperand", 5),
            Array("operator", 5, CT::Byte),
            Array("rtOperandType", 5, CT::Byte),
            Array("rtOperand", 5),
            Array("logic", 5, CT::Byte) }) },
        { "SpellMissile", "SpellMissileRec", Cols({
            "id", "flags", "defaultPitchMin", "defaultPitchMax", "defaultSpeedMin", "defaultSpeedMax", "randomizeFacingMin", "randomizeFacingMax",
            "randomizePitchMin", "randomizePitchMax", "randomizeSpeedMin", "randomizeSpeedMax", "gravity", "maxDuration", "collisionRadius" },
            { CT::Int, CT::UInt, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float,
              CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) },
        { "SpellMissileMotion", "SpellMissileMotionRec", Cols({ "id", "name", "scriptBody", "flags", "missileCount" }, { CT::Int, CT::String, CT::String, CT::UInt, CT::Int }) },
        { "SpellVisualKitAreaModel", "SpellVisualKitAreaModelRec", Cols({ "id", "name", "enumId" }, { CT::Int, CT::String, CT::Int }) },
        { "SpellVisualPrecastTransitions", "SpellVisualPrecastTransitionsRec", Cols({ "id", "precastLoadAnimName", "precastHoldAnimName" }, { CT::Int, CT::String, CT::String }) },
        { "SummonProperties", "SummonPropertiesRec", Cols({ "id", "control", "faction", "title", "slot", "flags" }, { CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::UInt }) },
        { "PowerDisplay", "PowerDisplayRec", Cols({ "id", "actualType", "globalStringBaseTag", "red", "green", "blue" }, { CT::Int, CT::Int, CT::String, CT::Byte, CT::Byte, CT::Byte }) },
        { "Resistances", "ResistancesRec", Cols({ "id", "flags", "fizzleSoundId", "name" }, { CT::Int, CT::UInt, CT::Int, CT::LocString }) },
        { "Vehicle", "VehicleRec", Join({
            Cols({ "id", "flags", "turnSpeed", "pitchSpeed", "pitchMin", "pitchMax" }, { CT::Int, CT::UInt, CT::Float, CT::Float, CT::Float, CT::Float }),
            Array("seatId", 8),
            Cols({ "mouseLookOffsetPitch", "cameraFadeDistScalarMin", "cameraFadeDistScalarMax", "cameraPitchOffset", "facingLimitRight", "facingLimitLeft",
                   "msslTrgtTurnLingering", "msslTrgtPitchLingering", "msslTrgtMouseLingering", "msslTrgtEndOpacity", "msslTrgtArcSpeed", "msslTrgtArcRepeat", "msslTrgtArcWidth" },
                 { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }),
            Array("msslTrgtImpactRadius", 2, CT::Float),
            Cols({ "msslTrgtArcTexture", "msslTrgtImpactTexture" }, { CT::String, CT::String }),
            Array("msslTrgtImpactModel", 2, CT::String),
            Cols({ "cameraYawOffset", "uiLocomotionType", "msslTrgtImpactTexRadius", "vehicleUIIndicatorId" }, { CT::Float, CT::Int, CT::Float, CT::Int }),
            Array("powerDisplayId", 3) }) },
        { "VehicleSeat", "VehicleSeatRec", Join({
            Cols({ "id", "flags", "attachmentId" }, { CT::Int, CT::UInt, CT::Int }),
            Cols({ "attachmentOffset[0]", "attachmentOffset[1]", "attachmentOffset[2]", "enterPreDelay", "enterSpeed", "enterGravity", "enterMinDuration", "enterMaxDuration", "enterMinArcHeight", "enterMaxArcHeight" },
                 { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }),
            Cols({ "enterAnimStart", "enterAnimLoop", "rideAnimStart", "rideAnimLoop", "rideUpperAnimStart", "rideUpperAnimLoop" }),
            Cols({ "exitPreDelay", "exitSpeed", "exitGravity", "exitMinDuration", "exitMaxDuration", "exitMinArcHeight", "exitMaxArcHeight" },
                 { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }),
            Cols({ "exitAnimStart", "exitAnimLoop", "exitAnimEnd" }),
            Cols({ "passengerYaw", "passengerPitch", "passengerRoll" }, { CT::Float, CT::Float, CT::Float }),
            Cols({ "passengerAttachmentId", "vehicleEnterAnim", "vehicleExitAnim", "vehicleRideAnimLoop", "vehicleEnterAnimBone", "vehicleExitAnimBone", "vehicleRideAnimLoopBone" }),
            Cols({ "vehicleEnterAnimDelay", "vehicleExitAnimDelay" }, { CT::Float, CT::Float }),
            Cols({ "vehicleAbilityDisplay", "enterUISoundId", "exitUISoundId", "uiSkin", "flagsB" }, { CT::Int, CT::Int, CT::Int, CT::Int, CT::UInt }),
            Cols({ "cameraEnteringDelay", "cameraEnteringDuration", "cameraExitingDelay", "cameraExitingDuration", "cameraOffset[0]", "cameraOffset[1]", "cameraOffset[2]",
                   "cameraPosChaseRate", "cameraFacingChaseRate", "cameraEnteringZoom", "cameraSeatZoomMin", "cameraSeatZoomMax" },
                 { CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float, CT::Float }) }) },
        { "VehicleUIIndSeat", "VehicleUIIndSeatRec", Cols({ "id", "vehicleUIIndicatorId", "virtualSeatIndex", "xPos", "yPos" }, { CT::Int, CT::Int, CT::Int, CT::Float, CT::Float }) },
        { "VehicleUIIndicator", "VehicleUIIndicatorRec", Cols({ "id", "backgroundTexture" }, { CT::Int, CT::String }) },
        { "SkillCostsData", "SkillCostsDataRec", Join({
            Cols({ "id", "skillCostsId" }),
            Array("cost", 3) }) },
        { "SkillTiers", "SkillTiersRec", Join({
            Cols({ "id" }),
            Array("cost", 16),
            Array("value", 16) }) },
        { "PetPersonality", "PetPersonalityRec", Join({
            Cols({ "id", "name" }, { CT::Int, CT::LocString }),
            Array("happinessThreshold", 3),
            Array("happinessDamage", 3, CT::Float) }) },
        { "Exhaustion", "ExhaustionRec", Cols({ "id", "xp", "factor", "outdoorHours", "innHours", "name", "threshold" },
            { CT::Int, CT::Int, CT::Float, CT::Float, CT::Float, CT::LocString, CT::Float }) },
        { "AuctionHouse", "AuctionHouseRec", Join({
            Cols({ "id", "factionId", "depositRate", "consignmentRate" }),
            Cols({ "name" }, { CT::LocString }) }) },
        { "BankBagSlotPrices", "BankBagSlotPricesRec", Cols({ "id", "cost" }) },
        { "CurrencyCategory", "CurrencyCategoryRec", Join({
            Cols({ "id", "flags" }, { CT::Int, CT::UInt }),
            Cols({ "name" }, { CT::LocString }) }) },
        { "CurrencyTypes", "CurrencyTypesRec", Cols({ "id", "itemId", "categoryId", "bitIndex" }) },
        { "DurabilityCosts", "DurabilityCostsRec", Join({
            Cols({ "id" }),
            Array("weaponSubClassCost", 21),
            Array("armorSubClassCost", 8) }) },
        { "DurabilityQuality", "DurabilityQualityRec", Cols({ "id", "data" }, { CT::Int, CT::Float }) },
        { "ItemCondExtCosts", "ItemCondExtCostsRec", Cols({ "id", "condExtendedCost", "itemExtendedCostEntry", "arenaSeason" }) },
        { "ItemPetFood", "ItemPetFoodRec", Join({
            Cols({ "id" }),
            Cols({ "name" }, { CT::LocString }) }) },
        { "ItemPurchaseGroup", "ItemPurchaseGroupRec", Join({
            Cols({ "id" }),
            Array("itemId", 8),
            Cols({ "name" }, { CT::LocString }) }) },
        { "ItemSubClassMask", "ItemSubClassMaskRec", Join({
            Cols({ "classId", "mask" }, { CT::Int, CT::UInt }),
            Cols({ "name" }, { CT::LocString }) }) },
        { "QuestInfo", "QuestInfoRec", Join({
            Cols({ "id" }),
            Cols({ "infoName" }, { CT::LocString }) }) },
        { "QuestXP", "QuestXPRec", Join({
            Cols({ "id" }),
            Array("difficulty", 10) }) },
        { "RandPropPoints", "RandPropPointsRec", Join({
            Cols({ "id" }),
            Array("epic", 5),
            Array("superior", 5),
            Array("good", 5) }) },
        { "ScalingStatValues", "ScalingStatValuesRec", Cols({ "id", "charLevel",
            "shoulderBudget", "trinketBudget", "weaponBudget1H", "rangedBudget",
            "clothShoulderArmor", "leatherShoulderArmor", "mailShoulderArmor", "plateShoulderArmor",
            "weaponDps1H", "weaponDps2H", "spellcasterDps1H", "spellcasterDps2H", "rangedDps", "wandDps",
            "spellPower", "primaryBudget", "tertiaryBudget",
            "clothCloakArmor", "clothChestArmor", "leatherChestArmor", "mailChestArmor", "plateChestArmor" }) },
        { "StableSlotPrices", "StableSlotPricesRec", Cols({ "id", "cost" }) },
        { "Stationery", "StationeryRec", Cols({ "id", "itemId", "texture", "flags" }, { CT::Int, CT::Int, CT::String, CT::UInt }) },
        { "MailTemplate", "MailTemplateRec", Join({
            Cols({ "id" }),
            Cols({ "subject", "body" }, { CT::LocString, CT::LocString }) }) },
        { "PetitionType", "PetitionTypeRec", Cols({ "id", "name", "type" }, { CT::Int, CT::String, CT::Int }) },
        { "LockType", "LockTypeRec", Join({
            Cols({ "id" }),
            Cols({ "name", "resourceName", "verb" }, { CT::LocString, CT::LocString, CT::LocString }),
            Cols({ "cursorName" }, { CT::String }) }) },
        { "Package", "PackageRec", Join({
            Cols({ "id", "icon", "cost" }, { CT::Int, CT::String, CT::Int }),
            Cols({ "name" }, { CT::LocString }) }) },
        { "BannedAddOns", "BannedAddOnsRec", Join({
            Cols({ "id" }),
            Array("nameMD5", 4),
            Array("versionMD5", 4),
            Cols({ "lastModified", "flags" }) }) },
        { "Cfg_Categories", "Cfg_CategoriesRec", Cols({ "id", "localeMask", "createCharsetMask", "flags", "name" }, { CT::Int, CT::UInt, CT::UInt, CT::Int, CT::LocString }) },
        { "Cfg_Configs", "Cfg_ConfigsRec", Cols({ "id", "realmType", "playerKillingAllowed", "roleplaying" }) },
        { "ChatProfanity", "ChatProfanityRec", Cols({ "id", "text", "language" }, { CT::Int, CT::String, CT::Int }) },
        { "DeclinedWord", "DeclinedWordRec", Cols({ "id", "word" }, { CT::Int, CT::String }) },
        { "DeclinedWordCases", "DeclinedWordCasesRec", Cols({ "id", "declinedWordId", "caseIndex", "declinedWord" }, { CT::Int, CT::Int, CT::Int, CT::String }) },
        { "GMSurveyAnswers", "GMSurveyAnswersRec", Cols({ "id", "sortIndex", "gmSurveyQuestionId", "answer" }, { CT::Int, CT::Int, CT::Int, CT::LocString }) },
        { "GMSurveyCurrentSurvey", "GMSurveyCurrentSurveyRec", Cols({ "id", "gmSurveyId" }) },
        { "GMSurveyQuestions", "GMSurveyQuestionsRec", Cols({ "id", "question" }, { CT::Int, CT::LocString }) },
        { "GMSurveySurveys", "GMSurveySurveysRec", Join({
            Cols({ "id" }),
            Array("questionIds", 10) }) },
        { "GMTicketCategory", "GMTicketCategoryRec", Cols({ "id", "category" }, { CT::Int, CT::LocString }) },
        { "GameTips", "GameTipsRec", Cols({ "id", "text" }, { CT::Int, CT::LocString }) },
        { "HolidayDescriptions", "HolidayDescriptionsRec", Cols({ "id", "description" }, { CT::Int, CT::LocString }) },
        { "HolidayNames", "HolidayNamesRec", Cols({ "id", "name" }, { CT::Int, CT::LocString }) },
        { "Holidays", "HolidaysRec", Join({
            Cols({ "id" }),
            Array("duration", 10),
            Array("date", 26),
            Cols({ "region", "looping" }),
            Array("calendarFlags", 10),
            Cols({ "holidayNameId", "holidayDescriptionId", "textureFilename", "priority", "calendarFilterType", "flags" }, { CT::Int, CT::Int, CT::String, CT::Int, CT::Int, CT::Int }) }) },
        { "LanguageWords", "LanguageWordsRec", Cols({ "id", "languageId", "word" }, { CT::Int, CT::Int, CT::String }) },
        { "Languages", "LanguagesRec", Cols({ "id", "name" }, { CT::Int, CT::LocString }) },
        { "NameGen", "NameGenRec", Cols({ "id", "name", "raceId", "sex" }, { CT::Int, CT::String, CT::Int, CT::Int }) },
        { "NamesProfanity", "NamesProfanityRec", Cols({ "id", "name", "language" }, { CT::Int, CT::String, CT::Int }) },
        { "NamesReserved", "NamesReservedRec", Cols({ "id", "name", "language" }, { CT::Int, CT::String, CT::Int }) },
        { "ServerMessages", "ServerMessagesRec", Cols({ "id", "text" }, { CT::Int, CT::LocString }) },
        { "SpamMessages", "SpamMessagesRec", Cols({ "id", "text" }, { CT::Int, CT::String }) },
        { "Startup_Strings", "Startup_StringsRec", Cols({ "id", "name", "message" }, { CT::Int, CT::String, CT::LocString }) },
        { "StringLookups", "StringLookupsRec", Cols({ "id", "string" }, { CT::Int, CT::String }) },
        { "WowError_Strings", "WowError_StringsRec", Cols({ "id", "name", "text" }, { CT::Int, CT::String, CT::LocString }) },
        { "EnvironmentalDamage", "EnvironmentalDamageRec", Cols({ "id", "enumId", "visualKitId" }) },
        { "FactionGroup", "FactionGroupRec", Cols({ "id", "maskId", "internalName", "name" }, { CT::Int, CT::Int, CT::String, CT::LocString }) },
        { "FileData", "FileDataRec", Cols({ "id", "filename", "filePath" }, { CT::Int, CT::String, CT::String }) },
        { "PageTextMaterial", "PageTextMaterialRec", Cols({ "id", "name" }, { CT::Int, CT::String }) },
        { "VideoHardware", "VideoHardwareRec", Cols({
            "id", "vendorId", "deviceId", "farclipIdx", "terrainLodDistIdx", "terrainShadowLod", "detailDoodadDensityIdx", "detailDoodadAlpha", "animatingDoodadIdx", "trilinear",
            "numLights", "specularity", "waterLodIdx", "particleDensityIdx", "unitDrawDistIdx", "smallCullDistIdx", "resolutionIdx", "baseMipLevel", "oglOverrides", "d3dOverrides",
            "fixLag", "multisample", "atlasDisable" }, {
            CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int,
            CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::Int, CT::String, CT::String,
            CT::Int, CT::Int, CT::Int }) },
        { "GameTables", "GameTablesRec", Cols({ "name", "numRows", "numColumns" }, { CT::String, CT::Int, CT::Int }) },
        { "gtBarberShopCostBase", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtChanceToMeleeCrit", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtChanceToMeleeCritBase", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtChanceToSpellCrit", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtChanceToSpellCritBase", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtCombatRatings", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtNPCManaCostScaler", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtOCTClassCombatRatingScalar", "GameTableRec", Cols({ "id", "data" }, { CT::Int, CT::Float }) },
        { "gtOCTRegenHP", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtOCTRegenMP", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtRegenHPPerSpt", "GameTableRec", Cols({ "data" }, { CT::Float }) },
        { "gtRegenMPPerSpt", "GameTableRec", Cols({ "data" }, { CT::Float }) },
    };
}
