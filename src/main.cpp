// Predictive Input Buffer (rewrite for Geometry Dash 2.209 / Geode v6)
//
// How it works
// ------------
// A hidden "shadow" PlayerObject is created next to the real player. Whenever you
// press or release the jump button, the mod copies the real player into the shadow,
// runs the game's own physics for a few frames (update -> checkCollisions ->
// updateRotation) and checks whether the shadow crashes.
//
//  * If applying the input now is safe              -> it is applied immediately.
//  * If it crashes now but is safe N frames later   -> the input is held back until then.
//  * If no delay inside the window helps            -> the input goes through unchanged.
//
// Because the real game physics is used, this works for every vehicle.
// Side effects of the simulation (effects, triggers, sounds, activation flags of
// orbs/pads/portals) are suppressed or restored afterwards.

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/modify/EffectGameObject.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <unordered_map>
#include <vector>

using namespace geode::prelude;

namespace pib {

    struct Pending {
        bool down;
        int age; // ticks spent waiting
    };

    struct ObjSnap {
        bool isActivated = false;
        bool ringPowered = false;
        bool activated = false;
        bool byP1 = false;
        bool byP2 = false;
        bool poweredOn = false;
        bool claimTouch = false;
    };

    inline PlayerObject* g_shadow = nullptr;
    inline bool g_sim = false;       // a simulation is running
    inline bool g_simDied = false;   // the shadow crashed
    inline bool g_simUnsafe = false; // the shadow touched something we can't simulate safely
    inline bool g_bypass = false;    // let handleButton through untouched
    inline float g_dt = 1.f / 240.f;

    inline std::array<std::deque<Pending>, 2> g_queue;
    inline std::unordered_map<GameObject*, ObjSnap> g_snap;

    // ---- settings -----------------------------------------------------------------
    inline bool optEnabled() { return Mod::get()->getSettingValue<bool>("enabled"); }
    inline int optWindow() {
        return static_cast<int>(std::clamp<int64_t>(Mod::get()->getSettingValue<int64_t>("window"), 1, 16));
    }
    inline int optLookahead() {
        return static_cast<int>(std::clamp<int64_t>(Mod::get()->getSettingValue<int64_t>("lookahead"), 2, 40));
    }
    inline bool optPress() { return Mod::get()->getSettingValue<bool>("buffer-press"); }
    inline bool optRelease() { return Mod::get()->getSettingValue<bool>("buffer-release"); }

    // One "frame" = 1/60 s. The game runs several physics ticks per frame (240 TPS by default).
    inline int ticksPerFrame() {
        float tps = g_dt > 0.f ? 1.f / g_dt : 240.f;
        return std::max(1, static_cast<int>(std::lround(tps / 60.f)));
    }

    // ---- shadow player ------------------------------------------------------------
    inline void destroyShadow() {
        for (auto& q : g_queue) q.clear();
        g_snap.clear();
        g_sim = false;
        if (g_shadow) {
            g_shadow->release();
            g_shadow = nullptr;
        }
    }

    inline void createShadow(GJBaseGameLayer* gl) {
        destroyShadow();
        auto* s = PlayerObject::create(1, 1, gl, gl->m_objectLayer, true);
        if (!s) {
            log::error("Could not create the shadow player, predictive buffer disabled for this level");
            return;
        }
        s->retain();
        s->setVisible(false);
        g_shadow = s;
    }

    inline bool isShadow(PlayerObject* p) { return g_sim && g_shadow && p == g_shadow; }

    inline void syncShadow(PlayerObject* real) {
        g_shadow->copyAttributes(real);
        g_shadow->m_isSecondPlayer = real->m_isSecondPlayer;
        g_shadow->m_isDead = false;
        g_shadow->m_isOnGround = real->m_isOnGround;
        g_shadow->m_yVelocity = real->m_yVelocity;
        g_shadow->m_touchedRing = real->m_touchedRing;
        g_shadow->m_touchedRings = real->m_touchedRings;
        g_shadow->m_holdingButtons = real->m_holdingButtons;
        g_shadow->setPosition(real->getPosition());
        g_shadow->setRotation(real->getRotation());
    }

    // ---- object state protection --------------------------------------------------
    inline bool interactive(GameObjectType t) {
        switch (t) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::Decoration:
            case GameObjectType::Slope:
            case GameObjectType::AnimatedHazard:
                return false;
            default:
                return true;
        }
    }

    inline void snapshotObjects(std::vector<GameObject*>* objs, int count) {
        if (!objs) return;
        int n = std::min<int>(count, static_cast<int>(objs->size()));
        for (int i = 0; i < n; ++i) {
            GameObject* o = (*objs)[i];
            if (!o || !interactive(o->m_objectType)) continue;
            if (g_snap.contains(o)) continue;
            ObjSnap s;
            s.isActivated = o->m_isActivated;
            s.ringPowered = o->m_isRingPoweredOn;
            if (auto* e = typeinfo_cast<EnhancedGameObject*>(o)) {
                s.activated = e->m_activated;
                s.byP1 = e->m_activatedByPlayer1;
                s.byP2 = e->m_activatedByPlayer2;
                s.poweredOn = e->m_poweredOn;
            }
            if (auto* r = typeinfo_cast<RingObject*>(o)) {
                s.claimTouch = r->m_claimTouch;
            }
            g_snap.emplace(o, s);
        }
    }

    inline void restoreObjects() {
        for (auto& [o, s] : g_snap) {
            o->m_isActivated = s.isActivated;
            o->m_isRingPoweredOn = s.ringPowered;
            if (auto* e = typeinfo_cast<EnhancedGameObject*>(o)) {
                e->m_activated = s.activated;
                e->m_activatedByPlayer1 = s.byP1;
                e->m_activatedByPlayer2 = s.byP2;
                e->m_poweredOn = s.poweredOn;
            }
            if (auto* r = typeinfo_cast<RingObject*>(o)) {
                r->m_claimTouch = s.claimTouch;
            }
        }
        g_snap.clear();
    }

    // ---- simulation ---------------------------------------------------------------
    inline void stepShadow(GJBaseGameLayer* gl) {
        g_shadow->update(g_dt);
        gl->checkCollisions(g_shadow, g_dt, false);
        g_shadow->updateRotation(g_dt);
    }

    // Applies `newDown` to the jump button after `applyAt` ticks and runs `horizon` ticks.
    // Returns true if the shadow did NOT crash.
    inline bool survives(GJBaseGameLayer* gl, PlayerObject* real, bool newDown, int applyAt, int horizon) {
        g_sim = true;
        g_simDied = false;
        g_simUnsafe = false;
        syncShadow(real);

        bool died = false;
        for (int t = 0; t < horizon; ++t) {
            if (t == applyAt) {
                if (newDown) g_shadow->pushButton(PlayerButton::Jump);
                else g_shadow->releaseButton(PlayerButton::Jump);
            }
            stepShadow(gl);
            if (g_simUnsafe) break; // can't predict further, assume fine
            if (g_simDied) {
                died = true;
                break;
            }
        }

        restoreObjects();
        g_sim = false;
        g_simUnsafe = false;
        return !died;
    }

    // true  -> apply the input now
    // false -> keep holding it back
    inline bool decideApply(GJBaseGameLayer* gl, int idx, bool down, int ageTicks) {
        int tpf = ticksPerFrame();
        int remaining = optWindow() * tpf - ageTicks;
        PlayerObject* p = idx == 0 ? gl->m_player1 : gl->m_player2;
        if (!g_shadow || !p || p->m_isDead || remaining <= 0) return true;

        int look = optLookahead() * tpf;
        if (survives(gl, p, down, 0, look)) return true;
        for (int k = tpf; k <= remaining; k += tpf) {
            if (survives(gl, p, down, k, k + look)) return false; // a later moment is safe, wait
        }
        return true; // nothing helps, don't interfere
    }

    inline bool active(GJBaseGameLayer* gl) {
        if (!g_shadow || g_sim || !optEnabled()) return false;
        auto* pl = typeinfo_cast<PlayLayer*>(gl);
        if (!pl) return false;
        if (pl->m_levelEndAnimationStarted) return false;
        return true;
    }

    inline void flushQueues(GJBaseGameLayer* gl) {
        int tpf = ticksPerFrame();
        int windowTicks = optWindow() * tpf;
        for (int idx = 0; idx < 2; ++idx) {
            auto& q = g_queue[idx];
            if (q.empty()) continue;
            for (auto& e : q) e.age++;

            while (!q.empty()) {
                auto& h = q.front();
                bool apply;
                if (h.age >= windowTicks) apply = true;
                else if (h.age % tpf != 0) apply = false; // only re-check once per frame
                else apply = decideApply(gl, idx, h.down, h.age);
                if (!apply) break;

                bool down = h.down;
                q.pop_front();
                g_bypass = true;
                gl->handleButton(down, static_cast<int>(PlayerButton::Jump), idx == 0);
                g_bypass = false;
            }
        }
    }

} // namespace pib

// ======================================================================================
// Hooks
// ======================================================================================

class $modify(PibBaseGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        constexpr int kJump = static_cast<int>(PlayerButton::Jump);
        if (pib::g_bypass || pib::g_sim || button != kJump || !pib::active(this) ||
            (!isPlayer1 && !this->m_gameState.m_isDualMode)) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }

        int idx = isPlayer1 ? 0 : 1;
        auto& q = pib::g_queue[idx];

        bool buffered = down ? pib::optPress() : pib::optRelease();
        if (!buffered && q.empty()) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }

        // keep the order of inputs: if something is already waiting, queue behind it
        if (!q.empty()) {
            q.push_back({down, 0});
            return;
        }

        if (pib::decideApply(this, idx, down, 0)) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
        } else {
            q.push_back({down, 0});
        }
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        pib::g_dt = dt;
        if (pib::active(this)) pib::flushQueues(this);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects, int objectCount, float dt) {
        if (pib::isShadow(player)) pib::snapshotObjects(objects, objectCount);
        GJBaseGameLayer::collisionCheckObjects(player, objects, objectCount, dt);
    }

    // Things the shadow must not do to the real level: stop the prediction instead.
    void toggleDualMode(GameObject* object, bool dual, PlayerObject* player, bool noEffects) {
        if (pib::g_sim) {
            pib::g_simUnsafe = true;
            return;
        }
        GJBaseGameLayer::toggleDualMode(object, dual, player, noEffects);
    }

    void toggleFlipped(bool flip, bool noEffects) {
        if (pib::g_sim) {
            pib::g_simUnsafe = true;
            return;
        }
        GJBaseGameLayer::toggleFlipped(flip, noEffects);
    }

    void playerWillSwitchMode(PlayerObject* player, GameObject* object) {
        if (pib::isShadow(player)) {
            pib::g_simUnsafe = true;
            return;
        }
        GJBaseGameLayer::playerWillSwitchMode(player, object);
    }

    void teleportPlayer(TeleportPortalObject* object, PlayerObject* player) {
        if (pib::isShadow(player)) {
            pib::g_simUnsafe = true;
            return;
        }
        GJBaseGameLayer::teleportPlayer(object, player);
    }

    void flipGravity(PlayerObject* object, bool flip, bool noEffects) {
        if (pib::isShadow(object)) noEffects = true;
        GJBaseGameLayer::flipGravity(object, flip, noEffects);
    }

    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (pib::g_sim) return;
        GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }
};

class $modify(PibPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        pib::createShadow(this);
        return true;
    }

    void onQuit() {
        pib::destroyShadow();
        PlayLayer::onQuit();
    }

    void resetLevel() {
        for (auto& q : pib::g_queue) q.clear();
        PlayLayer::resetLevel();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (pib::isShadow(player)) {
            pib::g_simDied = true;
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }
};

class $modify(PibPlayerObject, PlayerObject) {
    void incrementJumps() {
        if (pib::isShadow(this)) return;
        PlayerObject::incrementJumps();
    }

    void playSpiderDashEffect(CCPoint from, CCPoint to) {
        if (pib::isShadow(this)) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }

    void flipGravity(bool flip, bool noEffects) {
        if (pib::isShadow(this)) noEffects = true;
        PlayerObject::flipGravity(flip, noEffects);
    }

    void bumpPlayer(float bumpMod, int objectType, bool noEffects, GameObject* object) {
        if (pib::isShadow(this)) noEffects = true;
        PlayerObject::bumpPlayer(bumpMod, objectType, noEffects, object);
    }

    void propellPlayer(float yVelocity, bool noEffects, int objectType) {
        if (pib::isShadow(this)) noEffects = true;
        PlayerObject::propellPlayer(yVelocity, noEffects, objectType);
    }

    void playBumpEffect(int objectType, GameObject* player) {
        if (pib::isShadow(this)) return;
        PlayerObject::playBumpEffect(objectType, player);
    }

    void spawnCircle() {
        if (pib::isShadow(this)) return;
        PlayerObject::spawnCircle();
    }

    void spawnPortalCircle(ccColor3B color, float startRadius) {
        if (pib::isShadow(this)) return;
        PlayerObject::spawnPortalCircle(color, startRadius);
    }

    void spawnScaleCircle() {
        if (pib::isShadow(this)) return;
        PlayerObject::spawnScaleCircle();
    }
};

class $modify(PibGameObject, GameObject) {
    void playShineEffect() {
        if (pib::g_sim) return;
        GameObject::playShineEffect();
    }
};

class $modify(PibHardStreak, HardStreak) {
    void addPoint(CCPoint point) {
        if (pib::g_sim) return;
        HardStreak::addPoint(point);
    }
};

class $modify(PibEffectGameObject, EffectGameObject) {
    void triggerObject(GJBaseGameLayer* layer, int uniqueID, std::vector<int> const* remapKeys) {
        if (pib::g_sim) return;
        EffectGameObject::triggerObject(layer, uniqueID, remapKeys);
    }
};
