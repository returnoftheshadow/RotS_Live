#pragma once

struct weather_data;
struct room_data;

// CRTP base class managing a single function-local static instance of T.
template <class T>
class singleton {
public:
    // Constructs the function-local static T instance on first call and stores its address.
    static void create()
    {
        static T theInstance;
        m_pInstance = &theInstance;
    }

    // Returns a reference to the singleton instance created by create().
    // Bug: returns m_pInstance (T*) instead of *m_pInstance for return type T&; also invokes
    // non-static hooks and still returns when m_pInstance is null.
    static T& instance()
    {
        if (!m_pInstance) {
            if (m_bDestroyed) {
                on_instance_destroyed();
            } else {
                on_instance_not_created();
            }
        }
        return m_pInstance;
    }

protected:
    // Virtual destructor for derived singletons (does not reset m_pInstance or m_bDestroyed).
    virtual ~singleton() { }

    // Hook intended to run when instance() is called after destruction (no-op by default).
    virtual void on_instance_destroyed() {};
    // Hook intended to run when instance() is called before create() (no-op by default).
    virtual void on_instance_not_created() {};

private:
    // Non-copyable; left undefined so accidental copies fail to link.
    singleton<T>(const singleton<T>& other);
    singleton<T>& operator=(const singleton<T>&);

    // Pointer to the live singleton instance, or nullptr before create().
    static T* m_pInstance;
    // Flag intended to track destruction (checked in instance(), never updated by ~singleton()).
    static bool m_bDestroyed;
};

// CRTP singleton base for subsystems holding non-owning pointers to global weather and world.
template <class T>
class world_singleton {
public:
    // Constructs the function-local static T instance with `weather` and `world` on first call
    // and stores its address in m_pInstance.
    static void create(const weather_data& weather, const room_data* world)
    {
        static T theInstance(&weather, world);
        m_pInstance = &theInstance;
    }

    // Whether create has made the instance yet.
    static bool is_created() { return m_pInstance != nullptr; }

    // Returns a reference to the singleton instance; caller must ensure create() has run.
    // Bug: when m_pInstance is null, the error hooks are commented out and *m_pInstance is
    // dereferenced anyway.
    static T& instance()
    {
        if (!m_pInstance) {
            if (m_bDestroyed) {
                // on_instance_destroyed();
            } else {
                // on_instance_not_created();
            }
        }
        return *m_pInstance;
    }

protected:
    // Default constructor leaving m_weather and m_world null.
    world_singleton()
        : m_weather(0)
        , m_world(0)
    {
    }
    // Stores non-owning pointers to the game's weather_data and room_data array.
    world_singleton(const weather_data* weather, const room_data* world)
        : m_weather(weather)
        , m_world(world)
    {
    }

    // The instance is a function-local static, destroyed at exit; is_created() is false after.
    virtual ~world_singleton()
    {
        m_pInstance = nullptr;
        m_bDestroyed = true;
    }

    // Returns the weather_data passed to create(); requires m_weather to be non-null.
    const weather_data& get_weather() const { return *m_weather; }
    // Returns the room_data array pointer passed to create().
    const room_data* get_world() const { return m_world; }

    // Unused hook (commented out in instance()); no-op by default.
    virtual void on_instance_destroyed() {};
    // Unused hook (commented out in instance()); no-op by default.
    virtual void on_instance_not_created() {};

private:
    // Non-copyable; left undefined so accidental copies fail to link.
    world_singleton<T>(const world_singleton<T>& other);
    world_singleton<T>& operator=(const world_singleton<T>&);

    // Pointer to the live singleton instance, or nullptr before create() or after destruction.
    static T* m_pInstance;
    // Set to true by ~world_singleton() once the static instance is destroyed.
    static bool m_bDestroyed;

    // Non-owning pointer to the global weather_data passed to create().
    const weather_data* m_weather;
    // Non-owning pointer to the global room_data array passed to create().
    const room_data* m_world;
};
