#include "sim_fakes_compass.h"

#include <math.h>
#include <pthread.h>
#include <string.h>

typedef enum
{
    FIXTURE_DEFAULT,
    FIXTURE_NORMAL,
    FIXTURE_SWEEP,
    FIXTURE_SINGLE,
    FIXTURE_MISSING,
    FIXTURE_STRONG,
    FIXTURE_CONFLICT,
    FIXTURE_IMU_MISSING,
    FIXTURE_MOTION,
    FIXTURE_FACES,
    FIXTURE_STUCK,
    FIXTURE_OVERFLOW,
    FIXTURE_REAR_OVERFLOW,
} fixture_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static fixture_t s_mode;
static float s_radians;
static unsigned s_pose;
static imu_service_vector_t s_acceleration = {.z = 9.81F};
static imu_service_vector_t s_sweep_up = {.z = 1.0F};

bool sim_compass_set(const char *mode, double heading)
{
    static const char *const modes[] =
    {
        "default", "normal", "sweep", "single", "missing", "strong", "conflict", "imu_missing",
        "motion", "faces", "stuck", "overflow", "rear_overflow"
    };
    if (!mode || !(heading >= 0.0 && heading < 360.0))
    {
        return false;
    }
    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i)
    {
        if (strcmp(mode, modes[i]) == 0)
        {
            pthread_mutex_lock(&s_lock);
            s_mode = (fixture_t)i;
            s_radians = (float)(heading * M_PI / 180.0);
            s_pose = 0;
            pthread_mutex_unlock(&s_lock);
            return true;
        }
    }
    return false;
}

static bool _compass_sweeping(fixture_t mode)
{
    return mode == FIXTURE_SWEEP || mode == FIXTURE_STUCK || mode == FIXTURE_REAR_OVERFLOW;
}

bool sim_compass_imu(imu_service_sample_t *sample)
{
    pthread_mutex_lock(&s_lock);
    s_acceleration = sample->acceleration_mps2;
    const bool available = s_mode != FIXTURE_IMU_MISSING;
    if ((_compass_sweeping(s_mode) || s_mode == FIXTURE_FACES) &&
            s_pose != 0)
    {
        sample->acceleration_mps2 = (imu_service_vector_t)
        {
            9.81F * s_sweep_up.x, 9.81F * s_sweep_up.y, 9.81F * s_sweep_up.z
        };
    }
    else if (s_mode == FIXTURE_MOTION)
    {
        sample->angular_velocity_dps.z = 180.0F;
        sample->acceleration_mps2.z = 13.0F;
    }
    pthread_mutex_unlock(&s_lock);
    return available;
}

/* Construct the world field independently of the app's rotation and fit.
 * At the two poles of the screen's Y axis choose an arbitrary horizontal
 * tangent so the calibration fixture can turn on those faces too. */
static imu_service_vector_t _compass_field(imu_service_vector_t g, float heading)
{
    const float norm = sqrtf(g.x * g.x + g.y * g.y + g.z * g.z);
    const imu_service_vector_t up = {g.x / norm, g.y / norm, g.z / norm};
    const float horizontal = hypotf(up.z, up.x);
    const float rx = horizontal > 0.001F ? up.z / horizontal : 1.0F;
    const float rz = horizontal > 0.001F ? -up.x / horizontal : 0.0F;
    const float right = -30.0F * sinf(heading);
    const float forward = 30.0F * cosf(heading);
    const imu_service_vector_t field =
    {
        right *rx + forward *up.y *rz - 40.0F * up.x,
        forward *(up.z * rx - up.x * rz) - 40.0F * up.y,
        right *rz - forward *up.y *rx - 40.0F * up.z,
    };
    return field;
}

uint8_t sim_compass_read(float field_ut[2][3], bool valid[2])
{
    static const imu_service_vector_t axes[] =
    {
        {0, 0, 1}, {1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}, {0, 0, -1}
    };
    pthread_mutex_lock(&s_lock);
    imu_service_vector_t gravity = s_acceleration;
    float angle = s_radians;
    if (_compass_sweeping(s_mode))
    {
        /* Allow missed polls while the IMU and UI catch up, including
         * the final face where a stuck sensor needs eight distinct poses. */
        const unsigned turns = 12U;
        if (s_pose < turns * (sizeof(axes) / sizeof(axes[0])))
        {
            s_sweep_up = axes[s_pose / turns];
            gravity = s_sweep_up;
            angle = (float)(s_pose % turns) * (2.0F * (float)M_PI / turns);
            ++s_pose;
        }
        else
        {
            s_mode = FIXTURE_NORMAL;
        }
    }
    else if (s_mode == FIXTURE_FACES)
    {
        if (s_pose < 6U)
        {
            s_sweep_up = axes[s_pose];
            ++s_pose;
        }
        gravity = s_sweep_up;
        angle = 0.0F;
    }
    const fixture_t mode = s_mode;
    pthread_mutex_unlock(&s_lock);

    const bool overflow = mode == FIXTURE_OVERFLOW || (mode == FIXTURE_REAR_OVERFLOW && gravity.z < 0);
    valid[0] = mode != FIXTURE_MISSING;
    valid[1] = valid[0] && mode != FIXTURE_SINGLE && !overflow;
    if (mode == FIXTURE_DEFAULT)
    {
        const float samples[2][3] = {{18, -6, 35}, {17, -8, 34}};
        memcpy(field_ut, samples, sizeof(samples));
        return 0;
    }

    /* Different mounting rotations and offsets on opposite PCB faces. */
    const imu_service_vector_t a = _compass_field(gravity, angle);
    const imu_service_vector_t b = mode == FIXTURE_CONFLICT ?
                                   _compass_field(gravity, angle + (float)M_PI) : a;
    const float samples[2][3] =
    {
        {a.y - 13.0F, -a.x - 5.0F, a.z + 74.0F},
        {b.y - 14.0F, b.x - 9.0F, -b.z - 5.0F},
    };
    memcpy(field_ut, samples, sizeof(samples));
    if (mode == FIXTURE_STRONG)
    {
        field_ut[0][0] += 160.0F;
    }
    if (mode == FIXTURE_STUCK)
    {
        field_ut[1][2] = 0.0F;
    }
    return overflow ? 2U : 0U;
}
