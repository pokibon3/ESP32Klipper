// Temperature sensors on an MCU ADC pin: extras/thermistor.py (Steinhart-
// Hart thermistors, [thermistor <name>]), extras/adc_temperature.py
// (linear voltage / resistance tables: AD595 ... PT1000, [adc_temperature
// <name>]), the default thermistors of extras/temperature_sensors.cfg, and
// mcu.py MCU_adc (config_analog_in, query_analog_in, analog_in_state).
//
// Not ported: the sensors on other buses (MAX31865 and the other SPI
// chips, BME280 and the I2C sensors, DS18B20) and temperature_mcu /
// temperature_host / temperature_combined.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>

namespace kl {
namespace {

constexpr double KELVIN_TO_CELSIUS = -273.15;
// adc_temperature.py
constexpr double SAMPLE_TIME = 0.001;
constexpr int SAMPLE_COUNT = 8;
constexpr double REPORT_TIME = 0.300;
constexpr int RANGE_CHECK_COUNT = 4;

/****************************************************************
 * thermistor.py
 ****************************************************************/

struct Thermistor : TempConverter {
    double pullup, inline_resistor;
    double c1 = 0., c2 = 0., c3 = 0.;
    Thermistor(double pullup_, double inline_)
        : pullup(pullup_), inline_resistor(inline_) {}

    void setup_coefficients(double t1, double r1, double t2, double r2,
                            double t3, double r3)
    {
        // Calculate Steinhart-Hart coefficients from temp measurements.
        // Arrange samples as 3 linear equations and solve for c1, c2, c3.
        double inv_t1 = 1. / (t1 - KELVIN_TO_CELSIUS);
        double inv_t2 = 1. / (t2 - KELVIN_TO_CELSIUS);
        double inv_t3 = 1. / (t3 - KELVIN_TO_CELSIUS);
        double ln_r1 = std::log(r1);
        double ln_r2 = std::log(r2);
        double ln_r3 = std::log(r3);
        double ln3_r1 = std::pow(ln_r1, 3.), ln3_r2 = std::pow(ln_r2, 3.);
        double ln3_r3 = std::pow(ln_r3, 3.);

        double inv_t12 = inv_t1 - inv_t2, inv_t13 = inv_t1 - inv_t3;
        double ln_r12 = ln_r1 - ln_r2, ln_r13 = ln_r1 - ln_r3;
        double ln3_r12 = ln3_r1 - ln3_r2, ln3_r13 = ln3_r1 - ln3_r3;

        c3 = ((inv_t12 - inv_t13 * ln_r12 / ln_r13)
              / (ln3_r12 - ln3_r13 * ln_r12 / ln_r13));
        if (c3 <= 0.) {
            double beta = ln_r13 / inv_t13;
            setup_coefficients_beta(t1, r1, beta);
            return;
        }
        c2 = (inv_t12 - c3 * ln3_r12) / ln_r12;
        c1 = inv_t1 - c2 * ln_r1 - c3 * ln3_r1;
    }
    void setup_coefficients_beta(double t1, double r1, double beta)
    {
        // Calculate equivalent Steinhart-Hart coefficients from beta
        double inv_t1 = 1. / (t1 - KELVIN_TO_CELSIUS);
        double ln_r1 = std::log(r1);
        c3 = 0.;
        c2 = 1. / beta;
        c1 = inv_t1 - c2 * ln_r1;
    }
    double calc_temp(double adc) const override
    {
        // Calculate temperature from adc
        adc = std::max(.00001, std::min(.99999, adc));
        double r = pullup * adc / (1.0 - adc);
        double ln_r = std::log(r - inline_resistor);
        double inv_t = c1 + c2 * ln_r + c3 * std::pow(ln_r, 3.);
        return 1.0 / inv_t + KELVIN_TO_CELSIUS;
    }
    double calc_adc(double temp) const override
    {
        // Calculate adc reading from a temperature
        if (temp <= KELVIN_TO_CELSIUS)
            return 1.;
        double inv_t = 1. / (temp - KELVIN_TO_CELSIUS);
        double ln_r;
        if (c3) {
            // Solve for ln_r using Cardano's formula
            double y = (c1 - inv_t) / (2. * c3);
            double x = std::sqrt(std::pow(c2 / (3. * c3), 3.)
                                 + std::pow(y, 2.));
            ln_r = std::pow(x - y, 1. / 3.) - std::pow(x + y, 1. / 3.);
        } else {
            ln_r = (inv_t - c1) / c2;
        }
        double r = std::exp(ln_r) + inline_resistor;
        return r / (pullup + r);
    }
};

// thermistor.py PrinterThermistor() params ('beta' given: beta != 0)
struct ThermistorParams {
    double t1, r1, t2, r2, t3, r3, beta;
};

std::unique_ptr<TempConverter>
make_thermistor(ConfigSection sec, const ThermistorParams &p,
                std::string *)
{
    double pullup = sec.getfloat("pullup_resistor", 4700., NAN, NAN, 0.);
    double inline_resistor = sec.getfloat("inline_resistor", 0., 0.);
    auto t = std::make_unique<Thermistor>(pullup, inline_resistor);
    if (p.beta)
        t->setup_coefficients_beta(p.t1, p.r1, p.beta);
    else
        t->setup_coefficients(p.t1, p.r1, p.t2, p.r2, p.t3, p.r3);
    return t;
}

// The default thermistors (temperature_sensors.cfg)
const struct {
    const char *name;
    ThermistorParams p;
} kThermistors[] = {
    {"ATC Semitec 104GT-2", {20, 126800, 150, 1360, 300, 80.65, 0}},
    {"ATC Semitec 104NT-4-R025H42G", {25, 100000, 160, 1074, 300, 82.78, 0}},
    {"EPCOS 100K B57560G104F", {25, 100000, 150, 1641.9, 250, 226.15, 0}},
    {"Generic 3950", {25, 100000, 150, 1770, 250, 230, 0}},
    {"SliceEngineering 450", {25, 500000, 200, 3734, 400, 240, 0}},
    {"TDK NTCG104LH104JT1", {25, 100000, 50, 31230, 125, 2066, 0}},
    {"Honeywell 100K 135-104LAG-J01", {25, 100000, 0, 0, 0, 0, 3974}},
    {"NTC 100K MGB18-104F39050L32", {25, 100000, 0, 0, 0, 0, 4100}},
};

/****************************************************************
 * adc_temperature.py
 ****************************************************************/

// Helper code to perform linear interpolation
struct LinearInterpolate {
    std::vector<double> keys;
    std::vector<std::pair<double, double>> slopes; // (gain, offset)

    // samples: (key, value); false = "duplicate value" / "need at least
    // two samples" (*why)
    bool init(std::vector<std::pair<double, double>> samples,
              std::string *why)
    {
        std::sort(samples.begin(), samples.end());
        bool have_last = false;
        double last_key = 0., last_value = 0.;
        for (const auto &kv : samples) {
            double key = kv.first, value = kv.second;
            if (!have_last) {
                last_key = key;
                last_value = value;
                have_last = true;
                continue;
            }
            if (key <= last_key) {
                *why = "duplicate value";
                return false;
            }
            double gain = (value - last_value) / (key - last_key);
            double offset = last_value - last_key * gain;
            if (!slopes.empty() && slopes.back().first == gain
                && slopes.back().second == offset)
                continue;
            last_value = value;
            last_key = key;
            keys.push_back(key);
            slopes.emplace_back(gain, offset);
        }
        if (keys.empty()) {
            *why = "need at least two samples";
            return false;
        }
        keys.push_back(9999999999999.);
        slopes.push_back(slopes.back());
        return true;
    }
    double interpolate(double key) const
    {
        // bisect.bisect(): the first key above
        size_t pos = std::upper_bound(keys.begin(), keys.end(), key)
                     - keys.begin();
        return key * slopes[pos].first + slopes[pos].second;
    }
    double reverse_interpolate(double value) const
    {
        std::vector<double> values;
        for (size_t i = 0; i < keys.size(); i++)
            values.push_back(keys[i] * slopes[i].first + slopes[i].second);
        size_t n = values.size();
        size_t best = n - 1; // min(valid + [len(values) - 1])
        bool rising = values[0] < values[n - 2];
        for (size_t i = 0; i < n; i++) {
            if (rising ? values[i] >= value : values[i] <= value) {
                best = std::min(best, i);
                break;
            }
        }
        return (value - slopes[best].second) / slopes[best].first;
    }
};

// Linear style conversion chips calibrated from temperature measurements
struct LinearVoltage : TempConverter {
    LinearInterpolate li;
    double calc_temp(double adc) const override { return li.interpolate(adc); }
    double calc_adc(double temp) const override {
        return li.reverse_interpolate(temp);
    }
};

std::unique_ptr<TempConverter>
make_linear_voltage(ConfigSection sec,
                    const std::vector<std::pair<double, double>> &params,
                    std::string *err)
{
    double adc_voltage = sec.getfloat("adc_voltage", 5., NAN, NAN, 0.);
    double voltage_offset = sec.getfloat("voltage_offset", 0.0);
    std::vector<std::pair<double, double>> samples;
    for (const auto &tv : params) {
        double adc = (tv.second - voltage_offset) / adc_voltage;
        if (adc < 0. || adc > 1.)
            continue; // "Ignoring adc sample" (a log message in Klipper)
        samples.emplace_back(adc, tv.first);
    }
    auto lv = std::make_unique<LinearVoltage>();
    std::string why;
    if (!lv->li.init(samples, &why)) {
        *err = "adc_temperature " + why + " in heater " + sec.get_name();
        return nullptr;
    }
    return lv;
}

// Linear resistance calibrated from temperature measurements
struct LinearResistance : TempConverter {
    double pullup = 4700.;
    LinearInterpolate li;
    double calc_temp(double adc) const override
    {
        // Calculate temperature from adc
        adc = std::max(.00001, std::min(.99999, adc));
        double r = pullup * adc / (1.0 - adc);
        return li.interpolate(r);
    }
    double calc_adc(double temp) const override
    {
        // Calculate adc reading from a temperature
        double r = li.reverse_interpolate(temp);
        return r / (pullup + r);
    }
};

std::unique_ptr<TempConverter>
make_linear_resistance(ConfigSection sec,
                       const std::vector<std::pair<double, double>> &samples,
                       std::string *err)
{
    auto lr = std::make_unique<LinearResistance>();
    lr->pullup = sec.getfloat("pullup_resistor", 4700., NAN, NAN, 0.);
    std::vector<std::pair<double, double>> rt;
    for (const auto &tr : samples)
        rt.emplace_back(tr.second, tr.first);
    std::string why;
    if (!lr->li.init(rt, &why)) {
        *err = "adc_temperature " + why + " in heater " + sec.get_name();
        return nullptr;
    }
    return lr;
}

using Table = std::vector<std::pair<double, double>>;

const Table kAD595 = {
    {0., .0027}, {10., .101}, {20., .200}, {25., .250}, {30., .300},
    {40., .401}, {50., .503}, {60., .605}, {80., .810}, {100., 1.015},
    {120., 1.219}, {140., 1.420}, {160., 1.620}, {180., 1.817}, {200., 2.015},
    {220., 2.213}, {240., 2.413}, {260., 2.614}, {280., 2.817}, {300., 3.022},
    {320., 3.227}, {340., 3.434}, {360., 3.641}, {380., 3.849}, {400., 4.057},
    {420., 4.266}, {440., 4.476}, {460., 4.686}, {480., 4.896}};

const Table kAD597 = {
    {0., 0.}, {10., .097}, {20., .196}, {25., .245}, {30., .295},
    {40., 0.395}, {50., 0.496}, {60., 0.598}, {80., 0.802}, {100., 1.005},
    {120., 1.207}, {140., 1.407}, {160., 1.605}, {180., 1.801}, {200., 1.997},
    {220., 2.194}, {240., 2.392}, {260., 2.592}, {280., 2.794}, {300., 2.996},
    {320., 3.201}, {340., 3.406}, {360., 3.611}, {380., 3.817}, {400., 4.024},
    {420., 4.232}, {440., 4.440}, {460., 4.649}, {480., 4.857}, {500., 5.066}};

const Table kAD8494 = {
    {-180, -0.714}, {-160, -0.658}, {-140, -0.594}, {-120, -0.523},
    {-100, -0.446}, {-80, -0.365}, {-60, -0.278}, {-40, -0.188},
    {-20, -0.095}, {0, 0.002}, {20, 0.1}, {25, 0.125}, {40, 0.201},
    {60, 0.303}, {80, 0.406}, {100, 0.511}, {120, 0.617}, {140, 0.723},
    {160, 0.829}, {180, 0.937}, {200, 1.044}, {220, 1.151}, {240, 1.259},
    {260, 1.366}, {280, 1.473}, {300, 1.58}, {320, 1.687}, {340, 1.794},
    {360, 1.901}, {380, 2.008}, {400, 2.114}, {420, 2.221}, {440, 2.328},
    {460, 2.435}, {480, 2.542}, {500, 2.65}, {520, 2.759}, {540, 2.868},
    {560, 2.979}, {580, 3.09}, {600, 3.203}, {620, 3.316}, {640, 3.431},
    {660, 3.548}, {680, 3.666}, {700, 3.786}, {720, 3.906}, {740, 4.029},
    {760, 4.152}, {780, 4.276}, {800, 4.401}, {820, 4.526}, {840, 4.65},
    {860, 4.774}, {880, 4.897}, {900, 5.018}, {920, 5.138}, {940, 5.257},
    {960, 5.374}, {980, 5.49}, {1000, 5.606}, {1020, 5.72}, {1040, 5.833},
    {1060, 5.946}, {1080, 6.058}, {1100, 6.17}, {1120, 6.282}, {1140, 6.394},
    {1160, 6.505}, {1180, 6.616}, {1200, 6.727}};

const Table kAD8495 = {
    {-260, -0.786}, {-240, -0.774}, {-220, -0.751}, {-200, -0.719},
    {-180, -0.677}, {-160, -0.627}, {-140, -0.569}, {-120, -0.504},
    {-100, -0.432}, {-80, -0.355}, {-60, -0.272}, {-40, -0.184}, {-20, -0.093},
    {0, 0.003}, {20, 0.1}, {25, 0.125}, {40, 0.2}, {60, 0.301}, {80, 0.402},
    {100, 0.504}, {120, 0.605}, {140, 0.705}, {160, 0.803}, {180, 0.901},
    {200, 0.999}, {220, 1.097}, {240, 1.196}, {260, 1.295}, {280, 1.396},
    {300, 1.497}, {320, 1.599}, {340, 1.701}, {360, 1.803}, {380, 1.906},
    {400, 2.01}, {420, 2.113}, {440, 2.217}, {460, 2.321}, {480, 2.425},
    {500, 2.529}, {520, 2.634}, {540, 2.738}, {560, 2.843}, {580, 2.947},
    {600, 3.051}, {620, 3.155}, {640, 3.259}, {660, 3.362}, {680, 3.465},
    {700, 3.568}, {720, 3.67}, {740, 3.772}, {760, 3.874}, {780, 3.975},
    {800, 4.076}, {820, 4.176}, {840, 4.275}, {860, 4.374}, {880, 4.473},
    {900, 4.571}, {920, 4.669}, {940, 4.766}, {960, 4.863}, {980, 4.959},
    {1000, 5.055}, {1020, 5.15}, {1040, 5.245}, {1060, 5.339}, {1080, 5.432},
    {1100, 5.525}, {1120, 5.617}, {1140, 5.709}, {1160, 5.8}, {1180, 5.891},
    {1200, 5.98}, {1220, 6.069}, {1240, 6.158}, {1260, 6.245}, {1280, 6.332},
    {1300, 6.418}, {1320, 6.503}, {1340, 6.587}, {1360, 6.671}, {1380, 6.754}};

const Table kAD8496 = {
    {-180, -0.642}, {-160, -0.59}, {-140, -0.53}, {-120, -0.464},
    {-100, -0.392}, {-80, -0.315}, {-60, -0.235}, {-40, -0.15}, {-20, -0.063},
    {0, 0.027}, {20, 0.119}, {25, 0.142}, {40, 0.213}, {60, 0.308},
    {80, 0.405}, {100, 0.503}, {120, 0.601}, {140, 0.701}, {160, 0.8},
    {180, 0.9}, {200, 1.001}, {220, 1.101}, {240, 1.201}, {260, 1.302},
    {280, 1.402}, {300, 1.502}, {320, 1.602}, {340, 1.702}, {360, 1.801},
    {380, 1.901}, {400, 2.001}, {420, 2.1}, {440, 2.2}, {460, 2.3},
    {480, 2.401}, {500, 2.502}, {520, 2.603}, {540, 2.705}, {560, 2.808},
    {580, 2.912}, {600, 3.017}, {620, 3.124}, {640, 3.231}, {660, 3.34},
    {680, 3.451}, {700, 3.562}, {720, 3.675}, {740, 3.789}, {760, 3.904},
    {780, 4.02}, {800, 4.137}, {820, 4.254}, {840, 4.37}, {860, 4.486},
    {880, 4.6}, {900, 4.714}, {920, 4.826}, {940, 4.937}, {960, 5.047},
    {980, 5.155}, {1000, 5.263}, {1020, 5.369}, {1040, 5.475}, {1060, 5.581},
    {1080, 5.686}, {1100, 5.79}, {1120, 5.895}, {1140, 5.999}, {1160, 6.103},
    {1180, 6.207}, {1200, 6.311}};

const Table kAD8497 = {
    {-260, -0.785}, {-240, -0.773}, {-220, -0.751}, {-200, -0.718},
    {-180, -0.676}, {-160, -0.626}, {-140, -0.568}, {-120, -0.503},
    {-100, -0.432}, {-80, -0.354}, {-60, -0.271}, {-40, -0.184},
    {-20, -0.092}, {0, 0.003}, {20, 0.101}, {25, 0.126}, {40, 0.2},
    {60, 0.301}, {80, 0.403}, {100, 0.505}, {120, 0.605}, {140, 0.705},
    {160, 0.804}, {180, 0.902}, {200, 0.999}, {220, 1.097}, {240, 1.196},
    {260, 1.296}, {280, 1.396}, {300, 1.498}, {320, 1.599}, {340, 1.701},
    {360, 1.804}, {380, 1.907}, {400, 2.01}, {420, 2.114}, {440, 2.218},
    {460, 2.322}, {480, 2.426}, {500, 2.53}, {520, 2.634}, {540, 2.739},
    {560, 2.843}, {580, 2.948}, {600, 3.052}, {620, 3.156}, {640, 3.259},
    {660, 3.363}, {680, 3.466}, {700, 3.569}, {720, 3.671}, {740, 3.773},
    {760, 3.874}, {780, 3.976}, {800, 4.076}, {820, 4.176}, {840, 4.276},
    {860, 4.375}, {880, 4.474}, {900, 4.572}, {920, 4.67}, {940, 4.767},
    {960, 4.863}, {980, 4.96}, {1000, 5.055}, {1020, 5.151}, {1040, 5.245},
    {1060, 5.339}, {1080, 5.433}, {1100, 5.526}, {1120, 5.618}, {1140, 5.71},
    {1160, 5.801}, {1180, 5.891}, {1200, 5.981}, {1220, 6.07}, {1240, 6.158},
    {1260, 6.246}, {1280, 6.332}, {1300, 6.418}, {1320, 6.503}, {1340, 6.588},
    {1360, 6.671}, {1380, 6.754}};

Table
calc_pt100(double base = 100.)
{
    // Calc PT100/PT1000 resistances using Callendar-Van Dusen formula
    const double A = 3.9083e-3, B = -5.775e-7;
    Table out;
    for (int t = 0; t < 500; t += 10)
        out.emplace_back((double)t, base * (1. + A * t + B * t * t));
    return out;
}

Table
calc_ina826_pt100()
{
    // Standard circuit is 4400ohm pullup with 10x gain to 5V
    Table out;
    for (const auto &tr : calc_pt100())
        out.emplace_back(tr.first, 10. * 5. * tr.second / (4400. + tr.second));
    return out;
}

// Sensor types of Klipper that need a bus or a chip not ported here
const char *const kUnsupportedSensors[] = {
    "BME280", "BMP280", "BME680", "BMP180", "BMP388", "DS18B20", "SI7013",
    "SI7020", "SI7021", "SHT21", "HTU21D", "SHT3X", "AHT10", "AHT20", "AHT21",
    "LM75", "MAX6675", "MAX31855", "MAX31856", "MAX31865", "temperature_host",
    "temperature_mcu", "temperature_combined"};

} // namespace

/****************************************************************
 * Sensor types (heaters.py add_sensor_factory)
 ****************************************************************/

bool
Printer::load_sensor_types(std::set<std::string> *handled, std::string *err)
{
    // temperature_sensors.cfg: [adc_temperature] (the linear sensors),
    // then the default thermistors
    const std::pair<const char *, const Table *> volts[] = {
        {"AD595", &kAD595}, {"AD597", &kAD597}, {"AD8494", &kAD8494},
        {"AD8495", &kAD8495}, {"AD8496", &kAD8496}, {"AD8497", &kAD8497}};
    for (const auto &v : volts) {
        const Table *t = v.second;
        sensor_factories_[v.first] = [t](ConfigSection sec, std::string *e) {
            return make_linear_voltage(sec, *t, e);
        };
    }
    sensor_factories_["PT100 INA826"] = [](ConfigSection sec, std::string *e) {
        return make_linear_voltage(sec, calc_ina826_pt100(), e);
    };
    sensor_factories_["PT1000"] = [](ConfigSection sec, std::string *e) {
        return make_linear_resistance(sec, calc_pt100(1000.), e);
    };
    for (const auto &th : kThermistors) {
        ThermistorParams p = th.p;
        sensor_factories_[th.name] = [p](ConfigSection sec, std::string *e) {
            return make_thermistor(sec, p, e);
        };
    }
    // Custom sensors of printer.cfg: [thermistor <name>] (CustomThermistor)
    // and [adc_temperature <name>] (CustomLinearVoltage/-Resistance)
    for (const auto &name : config_.sections()) {
        ConfigSection sec = config_.getsection(name);
        if (name.compare(0, 11, "thermistor ") == 0) {
            std::string tname = name.substr(11);
            ThermistorParams p = {};
            p.t1 = sec.getfloat("temperature1", 0., KELVIN_TO_CELSIUS);
            if (!sec.has("temperature1"))
                sec.get("temperature1");
            p.r1 = sec.getfloat("resistance1", 0., 0.);
            if (!sec.has("resistance1"))
                sec.get("resistance1");
            if (sec.has("beta")) {
                p.beta = sec.getfloat("beta", 0., NAN, NAN, 0.);
            } else {
                const char *tn[] = {"temperature2", "temperature3"};
                const char *rn[] = {"resistance2", "resistance3"};
                double t[2], r[2];
                for (int i = 0; i < 2; i++) {
                    t[i] = sec.getfloat(tn[i], 0., KELVIN_TO_CELSIUS);
                    if (!sec.has(tn[i]))
                        sec.get(tn[i]);
                    r[i] = sec.getfloat(rn[i], 0., 0.);
                    if (!sec.has(rn[i]))
                        sec.get(rn[i]);
                }
                std::vector<std::pair<double, double>> tr = {
                    {p.t1, p.r1}, {t[0], r[0]}, {t[1], r[1]}};
                std::sort(tr.begin(), tr.end());
                p.t1 = tr[0].first; p.r1 = tr[0].second;
                p.t2 = tr[1].first; p.r2 = tr[1].second;
                p.t3 = tr[2].first; p.r3 = tr[2].second;
            }
            sensor_factories_[tname] = [p](ConfigSection s, std::string *e) {
                return make_thermistor(s, p, e);
            };
            handled->insert(name);
        } else if (name.compare(0, 16, "adc_temperature ") == 0) {
            std::string tname = name.substr(16);
            Table params;
            bool resistance = sec.has("resistance1");
            for (int i = 1; i < 1000; i++) {
                std::string tn = "temperature" + std::to_string(i);
                if (!sec.has(tn))
                    break;
                double t = sec.getfloat(tn, 0.);
                std::string vn = (resistance ? "resistance" : "voltage")
                                 + std::to_string(i);
                double v = sec.getfloat(vn, 0.);
                if (!sec.has(vn))
                    sec.get(vn);
                params.emplace_back(t, v);
            }
            if (resistance)
                sensor_factories_[tname] = [params](ConfigSection s,
                                                    std::string *e) {
                    return make_linear_resistance(s, params, e);
                };
            else
                sensor_factories_[tname] = [params](ConfigSection s,
                                                    std::string *e) {
                    return make_linear_voltage(s, params, e);
                };
            handled->insert(name);
        }
    }
    if (config_.has_error()) {
        *err = config_.error();
        return false;
    }
    return true;
}

Printer::AdcSensor *
Printer::setup_sensor(ConfigSection sec, std::string *err)
{
    // PrinterHeaters.setup_sensor()
    set_section_order(sec.get_name());
    std::string sensor_type = sec.get("sensor_type");
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    auto it = sensor_factories_.find(sensor_type);
    if (it == sensor_factories_.end()) {
        for (const char *u : kUnsupportedSensors)
            if (sensor_type == u) {
                *err = "Temperature sensor '" + sensor_type
                       + "' is not supported yet";
                return nullptr;
            }
        *err = "Unknown temperature sensor '" + sensor_type + "'";
        return nullptr;
    }
    std::unique_ptr<TempConverter> conv = it->second(sec, err);
    if (!conv)
        return nullptr;
    // PrinterADCtoTemperature: ppins.setup_pin('adc', sensor_pin)
    auto a = std::make_unique<AdcSensor>();
    a->name = sec.get_name();
    if (!lookup_pin(sec.get("sensor_pin"), false, false, nullptr, &a->pin,
                    err))
        return nullptr;
    if (config_.has_error()) {
        *err = config_.error();
        return nullptr;
    }
    a->conv = std::move(conv);
    AdcSensor *ap = a.get();
    mcu_.register_config_callback([this, ap] { adc_config(*ap); });
    adc_sensors_.push_back(std::move(a));
    return ap;
}

/****************************************************************
 * mcu.py MCU_adc
 ****************************************************************/

void
Printer::adc_config(AdcSensor &a)
{
    // MCU_adc._build_config() (setup_adc_sample() was called by
    // PrinterADCtoTemperature.setup_minmax())
    if (!a.sample_count)
        return;
    a.oid = mcu_.create_oid();
    mcu_.add_config_cmd(fmt("config_analog_in oid=%d pin=%s", a.oid,
                            a.pin.pin.c_str()));
    // get_query_slot()
    int64_t slot = mcu_.seconds_to_clock(a.oid * .01);
    double t = (double)(int64_t)(mcu_.estimated_print_time(monotonic()) + 1.5);
    int64_t clock = mcu_.print_time_to_clock(t) + slot;
    int64_t sample_ticks = mcu_.seconds_to_clock(a.sample_time);
    double mcu_adc_max = mcu_.parser().get_constant_float("ADC_MAX");
    double max_adc = a.sample_count * mcu_adc_max;
    a.inv_max_adc = 1.0 / max_adc;
    a.report_clock = mcu_.seconds_to_clock(a.report_time);
    int64_t min_sample = std::max<int64_t>(
        0, std::min<int64_t>(0xffff, (int64_t)(a.min_sample * max_adc)));
    int64_t max_sample = std::max<int64_t>(
        0, std::min<int64_t>(0xffff,
                             (int64_t)std::ceil(a.max_sample * max_adc)));
    AdcSensor *ap = &a;
    const char *oldcmd = "query_analog_in oid=%c clock=%u sample_ticks=%u"
                         " sample_count=%c rest_ticks=%u min_value=%hu"
                         " max_value=%hu range_check_count=%c";
    if (mcu_.lookup_command(oldcmd)) {
        mcu_.add_config_cmd(
            fmt("query_analog_in oid=%d clock=%lld sample_ticks=%lld"
                " sample_count=%d rest_ticks=%lld min_value=%lld"
                " max_value=%lld range_check_count=%d", a.oid,
                (long long)clock, (long long)sample_ticks, a.sample_count,
                (long long)a.report_clock, (long long)min_sample,
                (long long)max_sample, a.range_check_count), true);
        mcu_.serial().register_response(
            "analog_in_state", a.oid, [this, ap](const MsgParams &p) {
                // _old_handle_analog_in_state()
                ap->handle_samples(*this, (uint32_t)p.get("next_clock"),
                                   {(uint16_t)p.get("value")});
            });
        return;
    }
    const int BYTES_PER_SAMPLE = 2;
    int bytes_per_report = 1 * BYTES_PER_SAMPLE; // batch_num 1
    mcu_.add_config_cmd(
        fmt("query_analog_in oid=%d clock=%lld sample_ticks=%lld"
            " sample_count=%d rest_ticks=%lld bytes_per_report=%d"
            " min_value=%lld max_value=%lld range_check_count=%d", a.oid,
            (long long)clock, (long long)sample_ticks, a.sample_count,
            (long long)a.report_clock, bytes_per_report,
            (long long)min_sample, (long long)max_sample,
            a.range_check_count), true);
    mcu_.serial().register_response(
        "analog_in_state", a.oid, [this, ap](const MsgParams &p) {
            // _handle_analog_in_state()
            std::string raw = p.get_str("values");
            std::vector<uint16_t> values;
            for (size_t i = 0; i + 1 < raw.size(); i += 2)
                values.push_back((uint16_t)((uint8_t)raw[i]
                                            | (uint8_t)raw[i + 1] << 8));
            ap->handle_samples(*this, (uint32_t)p.get("next_clock"), values);
        });
}

void
Printer::AdcSensor::handle_samples(Printer &p, uint64_t next_clock32,
                                   const std::vector<uint16_t> &values)
{
    // Serial thread
    if (values.empty())
        return;
    Mcu &mcu = p.mcu_;
    int64_t next_clock = mcu.clocksync().clock32_to_clock64(
        (uint32_t)next_clock32);
    size_t num = values.size();
    double read_time = 0., value = 0.;
    for (size_t i = 0; i < num; i++) {
        read_time = mcu.clocksync().clock_to_print_time(
            (double)(next_clock - (int64_t)(num - i) * report_clock));
        value = values[i] * inv_max_adc;
    }
    {
        std::lock_guard<std::mutex> g(lock);
        last_read_time = read_time;
        last_value = value;
    }
    // PrinterADCtoTemperature.adc_callback(): the last sample
    if (callback)
        callback(read_time + SAMPLE_COUNT * SAMPLE_TIME,
                 conv->calc_temp(value));
}

void
Printer::AdcSensor::setup_minmax(double min_temp, double max_temp)
{
    // PrinterADCtoTemperature.setup_minmax(): MCU_adc.setup_adc_sample()
    double a0 = conv->calc_adc(min_temp), a1 = conv->calc_adc(max_temp);
    report_time = REPORT_TIME;
    sample_time = SAMPLE_TIME;
    sample_count = SAMPLE_COUNT;
    min_sample = std::min(a0, a1);
    max_sample = std::max(a0, a1);
    range_check_count = RANGE_CHECK_COUNT;
}

} // namespace kl
