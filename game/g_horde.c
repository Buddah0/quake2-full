/*
==============================================================================

g_horde.c -- Horde_waves

Single player horde mode:
  - stock map monsters are removed at load and their positions become
    spawn spots (Horde_RecordSpot, called from SpawnEntities)
  - on a map with an arena (base1), monsters spawn at random clear points
    inside that room instead, the player starts there and the arena door
    is locked; the level exit is never spawned in horde mode
  - 2 waves of monsters, then the Tank Commander boss wave (wave 3), then
    victory (kept short for the demo)
  - COD Zombies style points: +75 per hit that leaves a monster alive,
    +100 per kill, +500 for the boss kill (client->pers.horde_points)
  - Shop: a glowing backpack in the arena. Between waves, aim at it and
    press E to open a menu (the CTF menus in p_menu.c) and spend points
    on weapons, or on an ammo refill for one already owned. The
    countdown pauses while the menu is open.
  - GunTree: U opens the upgrade menu between waves. The M1911, Ithaca
    37 and MP5K each have 3 tiers bought in order (client->pers.
    horde_upgrades); p_weapon.c reads them with Horde_UpgradeLevel.
  - Perks: P opens the perk menu between waves. 5 passive perks
    (client->pers.horde_perks), read with Horde_HasPerk where each
    effect lives; they are lost on death/restart like everything in pers.

All wave state lives in level_locals_t (level.horde_*). It holds no
pointers, so savegames write and read it with the rest of "level".

==============================================================================
*/

#include "g_local.h"

void ED_CallSpawn (edict_t *ent);	// g_spawn.c (m_medic.c declares it the same way)

// tunables
#define HORDE_BREAK_TIME		10		// seconds of countdown before each wave
#define HORDE_SPAWN_INTERVAL	1.0		// seconds between two spawns
#define HORDE_MAX_ALIVE			8		// at most this many live monsters at once
#define HORDE_MIN_SPAWN_DIST	256		// preferred distance from the player
#define HORDE_MIN_SPAWN_CLOSE	128		// never spawn closer than this
#define HORDE_ARENA_TRIES		12		// random arena points tried per pass
#define HORDE_ARENA_LIFT		8		// test boxes this far above standing height

#define HORDE_POINTS_HIT		75		// raised for the demo so the shop can be shown
#define HORDE_POINTS_KILL		100
#define HORDE_POINTS_BOSS		500

#define HORDE_BOSS_CLASSNAME	"monster_tank_commander"

// Shop
#define HORDE_SHOP_CLASSNAME	"horde_shop"
#define HORDE_SHOP_MODEL		"models/items/pack/tris.md2"	// the stock ammo pack
#define HORDE_SHOP_DIST			96		// from the arena center, see Horde_SpawnShop
#define HORDE_SHOP_RANGE		128		// how close the player must be to use it
#define HORDE_SHOP_LEAVE		192		// the shop menu closes past this distance
#define HORDE_SHOP_FIRST		3		// menu line of the first item (see Horde_OpenShop)

typedef struct
{
	char	*classname;		// itemlist entry (names come from its pickup_name)
	int		cost;			// a refill for an owned one costs half
} horde_shop_item_t;

static const horde_shop_item_t horde_shop_items[] =
{
	{ "weapon_shotgun",			500 },	// Ithaca 37
	{ "weapon_machinegun",		750 },	// MP5K
	{ "weapon_supershotgun",	1000 },	// SPAS-12
	{ "weapon_grenadelauncher",	1000 },	// China Lake
	{ "weapon_hyperblaster",	1250 },	// AK-47
	{ "weapon_chaingun",		1250 },	// M60
	{ "weapon_rocketlauncher",	1500 },	// M72 LAW
	{ "weapon_railgun",			1500 },	// L96A1
	{ "weapon_bfg",				2000 },	// M202 Flash
	{ "ammo_grenades",			250 }	// Frag Grenades
};
#define HORDE_SHOP_NUM_ITEMS	(sizeof(horde_shop_items) / sizeof(horde_shop_items[0]))

// GunTree
#define HORDE_TREE_FIRST		3		// menu line of the first gun header (see Horde_OpenUpgrades)
#define HORDE_TREE_LINES		(1 + HORDE_TREE_TIERS)	// header + tiers per gun

static const int horde_tree_costs[HORDE_TREE_TIERS] = { 250, 500, 750 };

typedef struct
{
	char	*classname;					// the gun's itemlist entry
	char	*tiers[HORDE_TREE_TIERS];	// names shown in the menu
} horde_tree_gun_t;

static const horde_tree_gun_t horde_tree_guns[HORDE_TREE_GUNS] =
{
	{ "weapon_blaster",		{"Hollow Points", "Rapid Fire", "Explosive Rnds"} },	// HORDE_TREE_M1911
	{ "weapon_shotgun",		{"Tight Choke", "Buckshot", "Fast Pump"} },				// HORDE_TREE_ITHACA
	{ "weapon_machinegun",	{"Heavy Rounds", "Stabilizer", "Double Tap"} }			// HORDE_TREE_MP5K
};

// Perks
#define HORDE_PERK_FIRST		3		// menu line of the first perk (see Horde_OpenPerks)
#define HORDE_LASTCHANCE_HEALTH	50		// health after Last Chance gets you up
#define HORDE_LASTCHANCE_FRAMES	30		// 3 s of invulnerability after it
#define HORDE_BLOODOATH_FRAMES	100		// 10 s of invulnerability at each wave start

typedef struct
{
	char	*name;		// menu, HUD (g_spawn.c statusbar) and messages
	int		cost;
	char	*effect;	// shown in the "Bought" message
} horde_perk_t;

static const horde_perk_t horde_perks[HORDE_NUM_PERKS] =
{
	{ "Last Chance",		500,	"get back up once instead of dying" },	// HORDE_PERK_LASTCHANCE
	{ "Quick Draw",			750,	"+50% damage" },						// HORDE_PERK_QUICKDRAW
	{ "Sleight of Hand",	750,	"2x faster weapon switch" },			// HORDE_PERK_SLEIGHT
	{ "Stamina Up",			1000,	"faster movement" },					// HORDE_PERK_STAMINA
	{ "Blood Oath",			2000,	"10 s invincible at each wave start" }	// HORDE_PERK_BLOODOATH
};

typedef struct
{
	int			count;			// regular monsters in the wave (boss not included)
	qboolean	boss;			// spawn the boss first
	int			pool_size;
	char		*pool[4];		// classnames picked at random
} horde_wave_t;

static const horde_wave_t horde_waves[HORDE_NUM_WAVES] =
{
	{ 6,	false,	1,	{"monster_soldier_light"} },
	{ 8,	false,	2,	{"monster_soldier_light", "monster_soldier"} },
	{ 6,	true,	3,	{"monster_soldier_ss", "monster_infantry", "monster_gunner"} }	// boss wave
};

typedef struct
{
	char	*mapname;
	vec3_t	center;			// player origin at the room's center ("viewpos" z - 22)
	float	yaw;			// facing for the moved player start
	float	radius;			// monsters spawn at most this far from the center
	char	*door_model;	// func_door kept shut ("*N" brush model), or NULL
} horde_arena_t;

// base1: the big room by the base2 exit, center measured in game with "viewpos";
// *19 is the door the player faces at the start
static const horde_arena_t horde_arena = { "base1", {-1362, 1626, -23}, 0, 448, "*19" };

/*
=================
Horde_Arena

The arena for the current map, or NULL to use the map monster spots.
=================
*/
static const horde_arena_t *Horde_Arena (void)
{
	if (!strcmp (level.mapname, horde_arena.mapname))
		return &horde_arena;
	return NULL;
}


/*
=================
Horde_RecordSpot

Called from SpawnEntities for each map monster, before it is freed.
=================
*/
void Horde_RecordSpot (edict_t *ent)
{
	if (level.horde_num_spots >= HORDE_MAX_SPOTS)
		return;

	VectorCopy (ent->s.origin, level.horde_spot_origin[level.horde_num_spots]);
	VectorCopy (ent->s.angles, level.horde_spot_angles[level.horde_num_spots]);
	level.horde_num_spots++;
}


/*
=================
Horde_PrecacheMonster

Runs the monster's own SP_monster_* function once and frees the edict:
that registers every model and sound it uses while the level is still
loading, and fills the sound index statics in its m_*.c file.
=================
*/
static void Horde_PrecacheMonster (char *classname)
{
	edict_t	*ent;

	memset (&st, 0, sizeof(st));
	ent = G_Spawn ();
	ent->classname = classname;
	ED_CallSpawn (ent);
	if (ent->inuse)
		G_FreeEdict (ent);
}

/*
=================
Horde_Precache

Called at the end of SpawnEntities. SpawnEntities also runs when a
savegame is loaded (before ReadLevel), so this keeps monster sounds
working after a load too. Skipped when no real map is loaded.
=================
*/
void Horde_Precache (void)
{
	int		w, p;
	int		total_monsters;

	if (deathmatch->value)
		return;

	// Cinematic and picture "maps" (idlog.cin at startup, ntro.cin, end.pcx)
	// also go through SpawnEntities, but with no world: SP_worldspawn never
	// ran, so g_edicts[0] is not in use. Linking a monster there makes the
	// engine walk a BSP tree that doesn't exist and crash.
	if (!g_edicts[0].inuse)
		return;

	total_monsters = level.total_monsters;	// monster_start counts every spawn

	for (w = 0; w < HORDE_NUM_WAVES; w++)
		for (p = 0; p < horde_waves[w].pool_size; p++)
			Horde_PrecacheMonster (horde_waves[w].pool[p]);
	Horde_PrecacheMonster (HORDE_BOSS_CLASSNAME);

	// tank gibs that worldspawn doesn't precache
	gi.modelindex ("models/objects/gibs/sm_metal/tris.md2");
	gi.modelindex ("models/objects/gibs/gear/tris.md2");

	// Shop: everything it sells, plus its own model and sounds
	for (p = 0; p < HORDE_SHOP_NUM_ITEMS; p++)
		PrecacheItem (FindItemByClassname (horde_shop_items[p].classname));
	gi.modelindex (HORDE_SHOP_MODEL);
	gi.soundindex ("misc/am_pkup.wav");
	gi.soundindex ("misc/keytry.wav");

	// Perks: Last Chance and Blood Oath use the stock invulnerability
	// (p_invulnerability HUD icon, protect sounds)
	PrecacheItem (FindItem ("Invulnerability"));

	level.total_monsters = total_monsters;

	gi.dprintf ("Horde: %i spawn spots\n", level.horde_num_spots);
}

/*
=================
Horde_LockDoor

Called from SpawnEntities for each entity, just before ED_CallSpawn.
The arena's door gets a targetname that nothing fires: SP_func_door
then never runs Think_SpawnDoorTrigger (the walk-up trigger), so
neither the player nor monsters can open it, and the areaportal it
would open stays shut.
=================
*/
void Horde_LockDoor (edict_t *ent)
{
	const horde_arena_t	*arena;

	if (deathmatch->value || !ent->classname || !ent->model)
		return;
	if (strcmp (ent->classname, "func_door"))
		return;
	arena = Horde_Arena ();
	if (!arena || !arena->door_model || strcmp (ent->model, arena->door_model))
		return;

	ent->targetname = "horde_locked";
	gi.dprintf ("Horde: arena door %s locked\n", ent->model);
}

/*
=================
Horde_SpawnShop

Shop: the shop is a plain solid entity with the ammo pack model,
spinning and glowing like an item (EF_ROTATE, RF_GLOW). It has no
think or touch function, so savegames need nothing for it; the player
finds it with a trace (Horde_LookingAtShop). It goes HORDE_SHOP_DIST
from the arena center: in front of the player start, else to the
left, right or behind, whichever is clear, then down to the floor.
=================
*/
static void Horde_SpawnShop (const horde_arena_t *arena)
{
	static const float	dirs[4][2] = { {1, 0}, {0, 1}, {0, -1}, {-1, 0} };
	edict_t				*ent;
	vec3_t				org, end, forward, right;
	trace_t				tr;
	int					i;

	ent = G_Spawn ();
	ent->classname = HORDE_SHOP_CLASSNAME;
	ent->s.modelindex = gi.modelindex (HORDE_SHOP_MODEL);
	ent->s.effects = EF_ROTATE;
	ent->s.renderfx = RF_GLOW;
	VectorSet (ent->mins, -16, -16, -16);
	VectorSet (ent->maxs, 16, 16, 16);
	ent->solid = SOLID_BBOX;
	ent->movetype = MOVETYPE_NONE;
	ent->takedamage = DAMAGE_NO;

	VectorSet (org, 0, arena->yaw, 0);
	AngleVectors (org, forward, right, NULL);

	for (i = 0; i < 4; i++)
	{
		VectorCopy (arena->center, org);
		VectorMA (org, dirs[i][0] * HORDE_SHOP_DIST, forward, org);
		VectorMA (org, -dirs[i][1] * HORDE_SHOP_DIST, right, org);	// +left
		tr = gi.trace (org, ent->mins, ent->maxs, org, NULL, MASK_SOLID);
		if (!tr.startsolid && !tr.allsolid)
			break;
	}
	if (i == 4)
	{
		gi.dprintf ("Horde: no room for the shop\n");
		G_FreeEdict (ent);
		return;
	}

	// down to the floor
	VectorCopy (org, end);
	end[2] -= 128;
	tr = gi.trace (org, ent->mins, ent->maxs, end, NULL, MASK_SOLID);
	VectorCopy (tr.endpos, ent->s.origin);
	gi.linkentity (ent);

	gi.dprintf ("Horde: shop at %s\n", vtos (ent->s.origin));
}

/*
=================
Horde_MoveStart

Called from SpawnEntities after Horde_Precache. On an arena map, moves
the new-game player start (the info_player_start without a targetname)
into the arena, so a run, and every restart, begins in the room.
=================
*/
void Horde_MoveStart (void)
{
	const horde_arena_t	*arena;
	edict_t				*spot;

	if (deathmatch->value || !g_edicts[0].inuse)
		return;
	arena = Horde_Arena ();
	if (!arena)
		return;

	spot = NULL;
	while ((spot = G_Find (spot, FOFS(classname), "info_player_start")) != NULL)
	{
		if (spot->targetname)
			continue;		// e.g. "base2": where you arrive coming back from base2
		VectorCopy (arena->center, spot->s.origin);
		VectorSet (spot->s.angles, 0, arena->yaw, 0);
		gi.dprintf ("Horde: player start moved into the %s arena\n", arena->mapname);
	}

	Horde_SpawnShop (arena);
}


/*
=================
Horde_Player

The first connected client (single player).
=================
*/
static edict_t *Horde_Player (void)
{
	int		i;
	edict_t	*ent;

	for (i = 1; i <= game.maxclients; i++)
	{
		ent = &g_edicts[i];
		if (ent->inuse && ent->client && ent->client->pers.connected)
			return ent;
	}
	return NULL;
}

/*
=================
Horde_CountAlive

Live monsters in the level. Scanning the edicts each frame is the
source of truth, so nothing has to be kept in step on death or load.
=================
*/
static int Horde_CountAlive (void)
{
	int		i;
	int		alive;
	edict_t	*ent;

	alive = 0;
	for (i = game.maxclients + 1; i < globals.num_edicts; i++)
	{
		ent = &g_edicts[i];
		if (!ent->inuse || !(ent->svflags & SVF_MONSTER))
			continue;
		if (ent->health <= 0 || ent->deadflag == DEAD_DEAD)
			continue;
		if (ent->monsterinfo.aiflags & AI_GOOD_GUY)
			continue;
		alive++;
	}
	return alive;
}


/*
=================
Horde_SpotVisible

Same test as visible() in g_ai.c, from the player's eye to a spot.
=================
*/
static qboolean Horde_SpotVisible (edict_t *player, vec3_t spot)
{
	vec3_t	eye;
	trace_t	tr;

	VectorCopy (player->s.origin, eye);
	eye[2] += player->viewheight;
	tr = gi.trace (eye, vec3_origin, vec3_origin, spot, player, MASK_OPAQUE);
	return (tr.fraction == 1.0);
}

/*
=================
Horde_SpotClear

Occupancy test with the monster's own bbox (no KillBox, which could
telefrag the player). A box that only touches the floor counts as in
solid, so the spot is tried a little higher; M_droptofloor puts the
monster back down. On success the usable origin is written to out.
=================
*/
static qboolean Horde_SpotClear (edict_t *ent, vec3_t spot, vec3_t out)
{
	int		lift;
	trace_t	tr;

	for (lift = 1; lift <= 17; lift += 8)
	{
		VectorCopy (spot, out);
		out[2] += lift;
		tr = gi.trace (out, ent->mins, ent->maxs, out, ent, MASK_MONSTERSOLID);
		if (!tr.startsolid && !tr.allsolid)
			return true;
	}
	return false;
}

/*
=================
Horde_SpotOk

The player rules for a spot, relaxed pass by pass:
pass 0 wants it far from the player and out of their sight,
pass 1 only far, pass 2 only not right next to them.
=================
*/
static qboolean Horde_SpotOk (edict_t *player, vec3_t spot, int pass)
{
	vec3_t	v;
	float	dist;

	VectorSubtract (spot, player->s.origin, v);
	dist = VectorLength (v);

	if (dist < HORDE_MIN_SPAWN_CLOSE)
		return false;
	if (pass < 2 && dist < HORDE_MIN_SPAWN_DIST)
		return false;
	if (pass < 1 && Horde_SpotVisible (player, spot))
		return false;
	return true;
}

/*
=================
Horde_PickSpot

Map monster spots: starts at a random one and returns the first that
passes Horde_SpotOk and is clear, or -1 if none is.
=================
*/
static int Horde_PickSpot (edict_t *ent, edict_t *player, vec3_t origin)
{
	int		pass, i, n, start, s;

	n = level.horde_num_spots;
	if (n <= 0)
		return -1;

	start = rand() % n;
	for (pass = 0; pass < 3; pass++)
	{
		for (i = 0; i < n; i++)
		{
			s = (start + i) % n;

			if (!Horde_SpotOk (player, level.horde_spot_origin[s], pass))
				continue;
			if (!Horde_SpotClear (ent, level.horde_spot_origin[s], origin))
				continue;

			return s;
		}
	}
	return -1;
}

/*
=================
Horde_ArenaPoint

A random point in the arena circle where this monster fits. The
monster's box is swept out from the center against the world only:
if the sweep stops early a wall is in the way, so the point is outside
the room (a doorway lets it through, which is fine). Then the point
must be free of the player, monsters and barrels. M_droptofloor puts
the monster on the floor afterwards.
=================
*/
static qboolean Horde_ArenaPoint (const horde_arena_t *arena, edict_t *ent, vec3_t out)
{
	vec3_t	start;
	float	angle, dist;
	trace_t	tr;

	VectorCopy (arena->center, start);
	start[2] += HORDE_ARENA_LIFT;

	// sqrt spreads the points evenly over the circle's area
	angle = random() * 2 * M_PI;
	dist = sqrt (random()) * arena->radius;
	VectorCopy (start, out);
	out[0] += cos (angle) * dist;
	out[1] += sin (angle) * dist;

	tr = gi.trace (start, ent->mins, ent->maxs, out, NULL, CONTENTS_SOLID|CONTENTS_WINDOW|CONTENTS_MONSTERCLIP);
	if (tr.startsolid || tr.allsolid || tr.fraction < 1.0)
		return false;

	tr = gi.trace (out, ent->mins, ent->maxs, out, ent, MASK_MONSTERSOLID);
	if (tr.startsolid || tr.allsolid)
		return false;

	return true;
}

/*
=================
Horde_PickArenaSpot

Same passes as Horde_PickSpot, with random arena points as candidates.
=================
*/
static qboolean Horde_PickArenaSpot (const horde_arena_t *arena, edict_t *ent, edict_t *player, vec3_t origin)
{
	int		pass, i;

	for (pass = 0; pass < 3; pass++)
		for (i = 0; i < HORDE_ARENA_TRIES; i++)
			if (Horde_ArenaPoint (arena, ent, origin) && Horde_SpotOk (player, origin, pass))
				return true;
	return false;
}

/*
=================
Horde_SpawnMonster

Same steps as use_target_spawner (g_target.c) and the medic revive
(m_medic.c): G_Spawn, set classname, ED_CallSpawn, place it, run its
first think now, then hand it the player as its enemy.
=================
*/
static qboolean Horde_SpawnMonster (char *classname, edict_t *player)
{
	edict_t				*ent;
	int					spot;
	qboolean			found;
	vec3_t				origin, angles, v;
	const horde_arena_t	*arena;

	arena = Horde_Arena ();
	if (!arena && level.horde_num_spots <= 0)	// no arena and no map spots
		return false;

	memset (&st, 0, sizeof(st));	// no map keys (item, etc.) left over
	ent = G_Spawn ();
	ent->classname = classname;
	ED_CallSpawn (ent);				// SP_monster_* -> walkmonster_start
	if (!ent->inuse)
		return false;
	if (!(ent->svflags & SVF_MONSTER))
	{
		G_FreeEdict (ent);
		return false;
	}
	gi.unlinkentity (ent);

	if (arena)
	{
		found = Horde_PickArenaSpot (arena, ent, player, origin);
		if (found)
		{
			VectorSubtract (player->s.origin, origin, v);	// face the player
			VectorSet (angles, 0, vectoyaw (v), 0);
		}
	}
	else
	{
		spot = Horde_PickSpot (ent, player, origin);
		found = (spot >= 0);
		if (found)
			VectorCopy (level.horde_spot_angles[spot], angles);
	}

	if (!found)
	{
		gi.dprintf ("Horde: no clear spot for %s\n", classname);
		level.total_monsters--;		// monster_start counted it
		G_FreeEdict (ent);
		return false;
	}

	VectorCopy (origin, ent->s.origin);
	VectorCopy (origin, ent->s.old_origin);
	VectorCopy (angles, ent->s.angles);
	gi.linkentity (ent);
	M_droptofloor (ent);

	// think is walkmonster_start_go: run it now so the monster is
	// standing (monster_start_go) before it gets an enemy
	if (ent->think)
	{
		ent->nextthink = level.time;
		ent->think (ent);
	}

	// hunt the player right away (HuntTarget -> monsterinfo.run)
	ent->enemy = player;
	FoundTarget (ent);

	return true;
}


/*
=================
Horde_StartWave
=================
*/
static void Horde_StartWave (edict_t *player)
{
	const horde_wave_t	*w;
	int					oath;

	level.horde_wave++;
	w = &horde_waves[level.horde_wave - 1];

	level.horde_to_spawn = w->count + (w->boss ? 1 : 0);
	level.horde_next_spawn = level.time;
	level.horde_state = HORDE_STATE_ACTIVE;

	// Perks: Blood Oath, the stock invulnerability for the wave's first
	// 10 s (T_Damage blocks the damage; p_view.c/p_hud.c do the glow,
	// tint, 3 s warning sound and HUD timer)
	oath = Horde_HasPerk (player, HORDE_PERK_BLOODOATH);
	if (oath && player->client->invincible_framenum < level.framenum + HORDE_BLOODOATH_FRAMES)
	{
		player->client->invincible_framenum = level.framenum + HORDE_BLOODOATH_FRAMES;
		gi.sound (player, CHAN_ITEM, gi.soundindex ("items/protect.wav"), 1, ATTN_NORM, 0);
	}

	if (w->boss)
		gi.centerprintf (player, "BOSS WAVE: TANK COMMANDER%s", oath ? "\nBlood Oath: 10 s invincible" : "");
	else
		gi.centerprintf (player, "WAVE %i%s", level.horde_wave, oath ? "\nBlood Oath: 10 s invincible" : "");
}

/*
=================
Horde_RunWave
=================
*/
static void Horde_RunWave (edict_t *player)
{
	const horde_wave_t	*w;
	char				*classname;

	if (level.horde_wave < 1 || level.horde_wave > HORDE_NUM_WAVES)
		return;
	w = &horde_waves[level.horde_wave - 1];

	if (level.horde_to_spawn > 0 && level.horde_alive < HORDE_MAX_ALIVE
		&& level.time >= level.horde_next_spawn)
	{
		if (w->boss && level.horde_to_spawn == w->count + 1)
			classname = HORDE_BOSS_CLASSNAME;		// the boss comes first
		else
			classname = w->pool[rand() % w->pool_size];

		if (Horde_SpawnMonster (classname, player))
		{
			level.horde_to_spawn--;
			level.horde_alive++;
		}
		level.horde_next_spawn = level.time + HORDE_SPAWN_INTERVAL;
	}

	if (level.horde_to_spawn == 0 && level.horde_alive == 0)
	{
		if (level.horde_wave >= HORDE_NUM_WAVES)
		{
			level.horde_state = HORDE_STATE_VICTORY;
			gi.centerprintf (player, "YOU SURVIVED ALL %i WAVES!", HORDE_NUM_WAVES);
		}
		else
		{
			level.horde_state = HORDE_STATE_COUNTDOWN;
			level.horde_next_time = level.time + HORDE_BREAK_TIME;
			gi.centerprintf (player, "Wave %i cleared!\nNext wave in %i", level.horde_wave, HORDE_BREAK_TIME);
		}
	}
}

/*
=================
Horde_LookingAtShop

Shop: true when the player's crosshair is on the shop and it is
within HORDE_SHOP_RANGE (same eye trace as the weapons use).
=================
*/
static qboolean Horde_LookingAtShop (edict_t *ent)
{
	vec3_t	start, end, forward;
	trace_t	tr;

	AngleVectors (ent->client->v_angle, forward, NULL, NULL);
	VectorCopy (ent->s.origin, start);
	start[2] += ent->viewheight;
	VectorMA (start, HORDE_SHOP_RANGE, forward, end);
	tr = gi.trace (start, NULL, NULL, end, ent, MASK_SHOT);

	return (tr.ent && tr.ent->classname && !strcmp (tr.ent->classname, HORDE_SHOP_CLASSNAME));
}

static void Horde_ShopSelect (edict_t *ent, pmenuhnd_t *hnd);

static void Horde_ShopClose (edict_t *ent, pmenuhnd_t *hnd)
{
	PMenu_Close (ent);
}

/*
=================
Horde_OpenShop

Shop: builds the menu text from the price table and the player's
inventory, and opens it with the cursor on line cur. PMenu_Open copies
the strings, so the buffers can be on the stack.
=================
*/
static void Horde_OpenShop (edict_t *ent, int cur)
{
	pmenu_t		menu[HORDE_SHOP_FIRST + HORDE_SHOP_NUM_ITEMS + 2];
	char		text[HORDE_SHOP_FIRST + HORDE_SHOP_NUM_ITEMS + 2][32];
	gitem_t		*it;
	int			i, n;
	char		name[24];

	memset (menu, 0, sizeof(menu));
	n = 0;

	menu[n].text = "*SHOP";
	menu[n++].align = PMENU_ALIGN_CENTER;
	Com_sprintf (text[n], sizeof(text[n]), "Points: %i", ent->client->pers.horde_points);
	menu[n].text = text[n];
	menu[n++].align = PMENU_ALIGN_CENTER;
	n++;	// blank

	for (i = 0; i < HORDE_SHOP_NUM_ITEMS; i++, n++)
	{
		it = FindItemByClassname (horde_shop_items[i].classname);
		if (ent->client->pers.inventory[ITEM_INDEX(it)])
		{
			Com_sprintf (name, sizeof(name), "%s ammo", it->pickup_name);
			Com_sprintf (text[n], sizeof(text[n]), "%-16s%5i", name, horde_shop_items[i].cost / 2);
		}
		else
			Com_sprintf (text[n], sizeof(text[n]), "%-16s%5i", it->pickup_name, horde_shop_items[i].cost);
		menu[n].text = text[n];
		menu[n].align = PMENU_ALIGN_LEFT;
		menu[n].SelectFunc = Horde_ShopSelect;
	}

	n++;	// blank
	menu[n].text = "Close";
	menu[n].align = PMENU_ALIGN_LEFT;
	menu[n++].SelectFunc = Horde_ShopClose;

	ent->client->showhelp = false;
	ent->client->showwelcome = false;
	ent->client->showinventory = false;
	PMenu_Open (ent, menu, cur, n, NULL);
}

/*
=================
Horde_ShopSelect

Shop: ENTER on an item line. A weapon not owned yet is given the way
Cmd_Give_f does it (spawn the item, Touch_Item, free it), so the stock
pickup code adds the weapon, its ammo, the sound, icon and switch. An
owned one gets its ammo topped up to the max with Add_Ammo instead.
Points are only taken when something was given.
=================
*/
static void Horde_ShopSelect (edict_t *ent, pmenuhnd_t *hnd)
{
	const horde_shop_item_t	*shop;
	gitem_t					*it, *ammo;
	edict_t					*it_ent;
	int						cur, cost;
	qboolean				owned, given;

	cur = hnd->cur;
	if (cur < HORDE_SHOP_FIRST || cur >= HORDE_SHOP_FIRST + HORDE_SHOP_NUM_ITEMS)
		return;
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		PMenu_Close (ent);
		return;
	}

	shop = &horde_shop_items[cur - HORDE_SHOP_FIRST];
	it = FindItemByClassname (shop->classname);
	owned = (ent->client->pers.inventory[ITEM_INDEX(it)] > 0);
	cost = owned ? shop->cost / 2 : shop->cost;

	if (ent->client->pers.horde_points < cost)
	{
		gi.cprintf (ent, PRINT_HIGH, "Not enough points for %s\n", it->pickup_name);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}

	if (owned)
	{
		ammo = FindItem (it->ammo);		// grenades are their own ammo
		given = (ammo && Add_Ammo (ent, ammo, 1000));	// clamped to the max
		if (given)
			gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/am_pkup.wav"), 1, ATTN_NORM, 0);
		else
			gi.cprintf (ent, PRINT_HIGH, "%s ammo is full\n", it->pickup_name);
	}
	else
	{
		it_ent = G_Spawn ();
		it_ent->classname = it->classname;
		SpawnItem (it_ent, it);
		Touch_Item (it_ent, ent, NULL, NULL);
		given = !it_ent->inuse;		// Touch_Item frees what it hands over
		if (it_ent->inuse)
			G_FreeEdict (it_ent);
	}

	if (!given)
	{
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}

	ent->client->pers.horde_points -= cost;
	gi.cprintf (ent, PRINT_HIGH, "Bought %s%s for %i points\n", it->pickup_name, owned ? " ammo" : "", cost);

	PMenu_Close (ent);
	Horde_OpenShop (ent, cur);	// redraw points and the bought line
}

/*
=================
Horde_ShopTooFar

Shop: true when the open menu is the shop's and the player has walked
more than HORDE_SHOP_LEAVE away from the shop (or it is gone).
=================
*/
static qboolean Horde_ShopTooFar (edict_t *ent)
{
	pmenuhnd_t	*hnd;
	edict_t		*shop;
	vec3_t		v;

	hnd = ent->client->menu;
	if (!hnd || hnd->num <= HORDE_SHOP_FIRST || hnd->entries[HORDE_SHOP_FIRST].SelectFunc != Horde_ShopSelect)
		return false;	// not the shop menu

	shop = G_Find (NULL, FOFS(classname), HORDE_SHOP_CLASSNAME);
	if (!shop)
		return true;

	VectorSubtract (shop->s.origin, ent->s.origin, v);
	return (VectorLength (v) > HORDE_SHOP_LEAVE);
}

/*
=================
Horde_Shop_f

Shop: the "shop" command (E). Toggles the shop menu; it only opens
between waves while the player aims at the shop.
=================
*/
void Horde_Shop_f (edict_t *ent)
{
	if (deathmatch->value || !ent->client || ent->health <= 0)
		return;

	if (ent->client->menu)
	{
		PMenu_Close (ent);
		return;
	}
	if (!Horde_LookingAtShop (ent))
		return;
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		gi.centerprintf (ent, "The shop opens between waves");
		return;
	}

	Horde_OpenShop (ent, HORDE_SHOP_FIRST);
}


/*
=================
Horde_UpgradeLevel

GunTree: tiers bought for a gun (HORDE_TREE_*), always 0 in deathmatch.
=================
*/
int Horde_UpgradeLevel (edict_t *ent, int gun)
{
	if (deathmatch->value || !ent->client || gun < 0 || gun >= HORDE_TREE_GUNS)
		return 0;
	return ent->client->pers.horde_upgrades[gun];
}

static void Horde_UpgradeSelect (edict_t *ent, pmenuhnd_t *hnd);

/*
=================
Horde_OpenUpgrades

GunTree: same menu building as Horde_OpenShop. Each gun gets a green
header line and one line per tier with its cost, or OWNED.
=================
*/
static void Horde_OpenUpgrades (edict_t *ent, int cur)
{
	pmenu_t		menu[HORDE_TREE_FIRST + HORDE_TREE_GUNS * HORDE_TREE_LINES + 2];
	char		text[HORDE_TREE_FIRST + HORDE_TREE_GUNS * HORDE_TREE_LINES + 2][32];
	gitem_t		*it;
	int			g, t, n;
	char		name[24];

	memset (menu, 0, sizeof(menu));
	n = 0;

	menu[n].text = "*GUN UPGRADES";
	menu[n++].align = PMENU_ALIGN_CENTER;
	Com_sprintf (text[n], sizeof(text[n]), "Points: %i", ent->client->pers.horde_points);
	menu[n].text = text[n];
	menu[n++].align = PMENU_ALIGN_CENTER;
	n++;	// blank

	for (g = 0; g < HORDE_TREE_GUNS; g++)
	{
		it = FindItemByClassname (horde_tree_guns[g].classname);
		Com_sprintf (text[n], sizeof(text[n]), "*%s", it->pickup_name);	// * = green
		menu[n].text = text[n];
		menu[n++].align = PMENU_ALIGN_LEFT;

		for (t = 0; t < HORDE_TREE_TIERS; t++, n++)
		{
			Com_sprintf (name, sizeof(name), " %s", horde_tree_guns[g].tiers[t]);
			if (ent->client->pers.horde_upgrades[g] > t)
				Com_sprintf (text[n], sizeof(text[n]), "%-16s%5s", name, "OWNED");
			else
				Com_sprintf (text[n], sizeof(text[n]), "%-16s%5i", name, horde_tree_costs[t]);
			menu[n].text = text[n];
			menu[n].align = PMENU_ALIGN_LEFT;
			menu[n].SelectFunc = Horde_UpgradeSelect;
		}
	}

	n++;	// blank
	menu[n].text = "Close";
	menu[n].align = PMENU_ALIGN_LEFT;
	menu[n++].SelectFunc = Horde_ShopClose;

	ent->client->showhelp = false;
	ent->client->showwelcome = false;
	ent->client->showinventory = false;
	PMenu_Open (ent, menu, cur, n, NULL);
}

/*
=================
Horde_UpgradeSelect

GunTree: ENTER on a tier line. The gun must be owned, the tier must be
the next one, and the points must be there.
=================
*/
static void Horde_UpgradeSelect (edict_t *ent, pmenuhnd_t *hnd)
{
	gitem_t		*it;
	int			cur, g, t, cost;

	cur = hnd->cur;
	if (cur < HORDE_TREE_FIRST || cur >= HORDE_TREE_FIRST + HORDE_TREE_GUNS * HORDE_TREE_LINES)
		return;
	g = (cur - HORDE_TREE_FIRST) / HORDE_TREE_LINES;
	t = (cur - HORDE_TREE_FIRST) % HORDE_TREE_LINES - 1;	// -1 is the header line
	if (t < 0)
		return;
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		PMenu_Close (ent);
		return;
	}

	it = FindItemByClassname (horde_tree_guns[g].classname);
	cost = horde_tree_costs[t];

	if (ent->client->pers.horde_upgrades[g] > t)
	{
		gi.cprintf (ent, PRINT_HIGH, "%s is already owned\n", horde_tree_guns[g].tiers[t]);
		return;
	}
	if (!ent->client->pers.inventory[ITEM_INDEX(it)])
	{
		gi.cprintf (ent, PRINT_HIGH, "Buy the %s from the shop first\n", it->pickup_name);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}
	if (ent->client->pers.horde_upgrades[g] < t)
	{
		gi.cprintf (ent, PRINT_HIGH, "Buy tier %i first\n", ent->client->pers.horde_upgrades[g] + 1);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}
	if (ent->client->pers.horde_points < cost)
	{
		gi.cprintf (ent, PRINT_HIGH, "Not enough points for %s\n", horde_tree_guns[g].tiers[t]);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}

	ent->client->pers.horde_points -= cost;
	ent->client->pers.horde_upgrades[g] = t + 1;
	gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/am_pkup.wav"), 1, ATTN_NORM, 0);
	gi.cprintf (ent, PRINT_HIGH, "Upgraded %s: %s for %i points\n", it->pickup_name, horde_tree_guns[g].tiers[t], cost);

	PMenu_Close (ent);
	Horde_OpenUpgrades (ent, cur);	// redraw points and the OWNED line
}

/*
=================
Horde_Upgrades_f

GunTree: the "upgrades" command (U). Toggles the upgrade menu, which
opens anywhere but only between waves.
=================
*/
void Horde_Upgrades_f (edict_t *ent)
{
	if (deathmatch->value || !ent->client || ent->health <= 0)
		return;

	if (ent->client->menu)
	{
		PMenu_Close (ent);
		return;
	}
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		gi.centerprintf (ent, "Upgrades open between waves");
		return;
	}

	Horde_OpenUpgrades (ent, HORDE_TREE_FIRST + 1);
}


/*
=================
Horde_HasPerk

Perks: 1 when the perk is owned, always 0 in deathmatch.
=================
*/
int Horde_HasPerk (edict_t *ent, int perk)
{
	if (deathmatch->value || !ent || !ent->client || perk < 0 || perk >= HORDE_NUM_PERKS)
		return 0;
	return ent->client->pers.horde_perks[perk] ? 1 : 0;
}

/*
=================
Horde_StuffSpeed

Perks: Stamina Up. The engine caps run speed at pm_maxspeed (300,
qcommon/pmove.c), and the client predicts with the same pmove, so the
game DLL can't raise the cap without the view stuttering. Instead the
run speed is set on the client, which builds each move as
cl_forwardspeed / cl_sidespeed x 2 when running (cl_input.c
CL_BaseMove): 120 runs at 240, 150 at the 300 cap. cl_run 1 makes
running the default (Shift walks). The speed cvars aren't archived;
cl_run is, to kazam\config.cfg. Same svc_stufftext as Weapons_StuffBinds.
Called from ClientBegin (new game, restart, savegame load) and when the
perk is bought.
=================
*/
void Horde_StuffSpeed (edict_t *ent)
{
	int		speed;

	if (deathmatch->value || !ent->client)
		return;

	speed = Horde_HasPerk (ent, HORDE_PERK_STAMINA) ? 150 : 120;

	gi.WriteByte (svc_stufftext);
	gi.WriteString (va ("cl_run 1\ncl_forwardspeed %i\ncl_sidespeed %i\n", speed, speed));
	gi.unicast (ent, true);
}

/*
=================
Horde_LastChance

Perks: Last Chance. Called first thing in player_die, before the
death path changes anything (inventory, GAME OVER, pm_type). With the
perk the player gets straight back up instead: the perk is used up (it
can be bought again next break), health goes to 50, and 3 s of the
stock invulnerability (glow, tint, HUD timer) give time to get clear.
T_Damage set FL_NO_KNOCKBACK on the "corpse" before Killed, so that is
undone. The console "kill" (MOD_SUICIDE) still kills.
=================
*/
qboolean Horde_LastChance (edict_t *self)
{
	gclient_t	*client;

	client = self->client;
	if (deathmatch->value || !client || self->deadflag)
		return false;
	if (!client->pers.horde_perks[HORDE_PERK_LASTCHANCE] || meansOfDeath == MOD_SUICIDE)
		return false;

	client->pers.horde_perks[HORDE_PERK_LASTCHANCE] = 0;
	self->health = HORDE_LASTCHANCE_HEALTH;
	self->flags &= ~FL_NO_KNOCKBACK;
	if (client->invincible_framenum < level.framenum + HORDE_LASTCHANCE_FRAMES)
		client->invincible_framenum = level.framenum + HORDE_LASTCHANCE_FRAMES;	// Blood Oath may already be longer

	gi.sound (self, CHAN_ITEM, gi.soundindex ("items/protect.wav"), 1, ATTN_NORM, 0);
	gi.centerprintf (self, "LAST CHANCE!\nBack on your feet");
	return true;
}

static void Horde_PerkSelect (edict_t *ent, pmenuhnd_t *hnd);

/*
=================
Horde_OpenPerks

Perks: same menu building as Horde_OpenShop, one line per perk with
its cost, or OWNED.
=================
*/
static void Horde_OpenPerks (edict_t *ent, int cur)
{
	pmenu_t		menu[HORDE_PERK_FIRST + HORDE_NUM_PERKS + 2];
	char		text[HORDE_PERK_FIRST + HORDE_NUM_PERKS + 2][32];
	int			i, n;

	memset (menu, 0, sizeof(menu));
	n = 0;

	menu[n].text = "*PERKS";
	menu[n++].align = PMENU_ALIGN_CENTER;
	Com_sprintf (text[n], sizeof(text[n]), "Points: %i", ent->client->pers.horde_points);
	menu[n].text = text[n];
	menu[n++].align = PMENU_ALIGN_CENTER;
	n++;	// blank

	for (i = 0; i < HORDE_NUM_PERKS; i++, n++)
	{
		if (ent->client->pers.horde_perks[i])
			Com_sprintf (text[n], sizeof(text[n]), "%-16s%5s", horde_perks[i].name, "OWNED");
		else
			Com_sprintf (text[n], sizeof(text[n]), "%-16s%5i", horde_perks[i].name, horde_perks[i].cost);
		menu[n].text = text[n];
		menu[n].align = PMENU_ALIGN_LEFT;
		menu[n].SelectFunc = Horde_PerkSelect;
	}

	n++;	// blank
	menu[n].text = "Close";
	menu[n].align = PMENU_ALIGN_LEFT;
	menu[n++].SelectFunc = Horde_ShopClose;

	ent->client->showhelp = false;
	ent->client->showwelcome = false;
	ent->client->showinventory = false;
	PMenu_Open (ent, menu, cur, n, NULL);
}

/*
=================
Horde_PerkSelect

Perks: ENTER on a perk line. It must not be owned already and the
points must be there.
=================
*/
static void Horde_PerkSelect (edict_t *ent, pmenuhnd_t *hnd)
{
	const horde_perk_t	*perk;
	int					cur, p;

	cur = hnd->cur;
	if (cur < HORDE_PERK_FIRST || cur >= HORDE_PERK_FIRST + HORDE_NUM_PERKS)
		return;
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		PMenu_Close (ent);
		return;
	}

	p = cur - HORDE_PERK_FIRST;
	perk = &horde_perks[p];

	if (ent->client->pers.horde_perks[p])
	{
		gi.cprintf (ent, PRINT_HIGH, "%s is already owned\n", perk->name);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}
	if (ent->client->pers.horde_points < perk->cost)
	{
		gi.cprintf (ent, PRINT_HIGH, "Not enough points for %s\n", perk->name);
		gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/keytry.wav"), 1, ATTN_NORM, 0);
		return;
	}

	ent->client->pers.horde_points -= perk->cost;
	ent->client->pers.horde_perks[p] = 1;
	if (p == HORDE_PERK_STAMINA)
		Horde_StuffSpeed (ent);	// faster from now on
	gi.sound (ent, CHAN_ITEM, gi.soundindex ("misc/am_pkup.wav"), 1, ATTN_NORM, 0);
	gi.cprintf (ent, PRINT_HIGH, "Bought %s: %s for %i points\n", perk->name, perk->effect, perk->cost);

	PMenu_Close (ent);
	Horde_OpenPerks (ent, cur);	// redraw points and the OWNED line
}

/*
=================
Horde_Perks_f

Perks: the "perks" command (P). Toggles the perk menu, which opens
anywhere but only between waves (same rules as Horde_Upgrades_f).
=================
*/
void Horde_Perks_f (edict_t *ent)
{
	if (deathmatch->value || !ent->client || ent->health <= 0)
		return;

	if (ent->client->menu)
	{
		PMenu_Close (ent);
		return;
	}
	if (level.horde_state != HORDE_STATE_COUNTDOWN)
	{
		gi.centerprintf (ent, "Perks open between waves");
		return;
	}

	Horde_OpenPerks (ent, HORDE_PERK_FIRST);
}


/*
=================
Horde_RunFrame

Called from G_RunFrame after every entity has thought and before the
HUD stats are built (ClientEndServerFrames).
=================
*/
void Horde_RunFrame (void)
{
	edict_t	*player;
	cvar_t	*welcomed;

	if (deathmatch->value || level.intermissiontime)
		return;

	player = Horde_Player ();
	if (!player || player->health <= 0 || player->deadflag)
		return;

	level.horde_alive = Horde_CountAlive ();

	switch (level.horde_state)
	{
	case HORDE_STATE_START:
		// Hud_Updates: welcome screen once per launch. Cvars live in the
		// engine, so this survives the "map" restart after GAME OVER;
		// flags 0 means it is not saved to config.cfg.
		welcomed = gi.cvar ("horde_welcomed", "0", 0);
		if (!welcomed->value)
		{
			gi.cvar_set ("horde_welcomed", "1");
			Horde_WelcomeScreen (player);
		}
		if (player->client->showhelp)
			break;	// countdown waits until the welcome/help screen is closed

		level.horde_state = HORDE_STATE_COUNTDOWN;
		level.horde_next_time = level.time + HORDE_BREAK_TIME;
		gi.centerprintf (player, "Survive %i waves!\nWave 1 in %i", HORDE_NUM_WAVES, HORDE_BREAK_TIME);
		break;

	case HORDE_STATE_COUNTDOWN:
		// Shop: walking away from the shop closes its menu
		if (Horde_ShopTooFar (player))
			PMenu_Close (player);

		// Shop: the countdown holds while a menu is open
		if (player->client->menu)
		{
			level.horde_next_time += FRAMETIME;
			break;
		}
		if (level.time >= level.horde_next_time)
		{
			Horde_StartWave (player);
			break;
		}
		if (level.time >= level.horde_shop_prompt && Horde_LookingAtShop (player))
		{
			gi.centerprintf (player, "Press E to open the shop");
			level.horde_shop_prompt = level.time + 2;
		}
		break;

	case HORDE_STATE_ACTIVE:
		Horde_RunWave (player);
		break;

	default:	// HORDE_STATE_VICTORY: nothing left to do
		break;
	}
}


/*
=================
Horde_MonsterHit

From T_Damage, after the health is taken, only when the monster is
still alive. A killing hit pays the kill instead, and a corpse
(health already <= 0) pays nothing.
=================
*/
void Horde_MonsterHit (edict_t *targ, edict_t *attacker)
{
	if (deathmatch->value || !attacker || !attacker->client)
		return;
	if (!(targ->svflags & SVF_MONSTER) || (targ->monsterinfo.aiflags & AI_GOOD_GUY))
		return;

	attacker->client->pers.horde_points += HORDE_POINTS_HIT;
}

/*
=================
Horde_MonsterKilled

From Killed, in the block that runs once per monster death.
=================
*/
void Horde_MonsterKilled (edict_t *targ, edict_t *attacker)
{
	if (deathmatch->value || !attacker || !attacker->client)
		return;

	if (targ->classname && !strcmp (targ->classname, HORDE_BOSS_CLASSNAME))
	{
		attacker->client->pers.horde_points += HORDE_POINTS_BOSS;
		gi.centerprintf (attacker, "BOSS DOWN!\n+%i points", HORDE_POINTS_BOSS);
	}
	else
		attacker->client->pers.horde_points += HORDE_POINTS_KILL;
}
