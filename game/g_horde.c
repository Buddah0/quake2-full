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

	level.horde_wave++;
	w = &horde_waves[level.horde_wave - 1];

	level.horde_to_spawn = w->count + (w->boss ? 1 : 0);
	level.horde_next_spawn = level.time;
	level.horde_state = HORDE_STATE_ACTIVE;

	if (w->boss)
		gi.centerprintf (player, "BOSS WAVE: TANK COMMANDER");
	else
		gi.centerprintf (player, "WAVE %i", level.horde_wave);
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
		if (level.time >= level.horde_next_time)
			Horde_StartWave (player);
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
