// Input shaper: extras/input_shaper.py, extras/shaper_defs.py and the
// matrix helpers of mathutil.py it uses.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "klippy_lite/platform.hpp"

namespace kl {

namespace {

/****************************************************************
 * mathutil.py (pseudo_inverse and what it needs), same order of
 * operations so the shapers come out bit-identical
 ****************************************************************/

using Mat = std::vector<std::vector<double>>;

Mat
mat_transp(const Mat &a)
{
    Mat r(a[0].size(), std::vector<double>(a.size()));
    for (size_t i = 0; i < a[0].size(); i++)
        for (size_t j = 0; j < a.size(); j++)
            r[i][j] = a[j][i];
    return r;
}

double
dot(const std::vector<double> &a, const std::vector<double> &b)
{
    // sum(map(operator.mul, a, b)): stops at the shorter one
    double s = 0.;
    for (size_t i = 0; i < a.size() && i < b.size(); i++)
        s += a[i] * b[i];
    return s;
}

Mat
mat_mul_transp(const Mat &a)
{
    size_t n = a.size();
    Mat res(n);
    for (size_t i = 0; i < n; i++)
        for (size_t j = 0; j <= i; j++)
            res[i].push_back(dot(a[i], a[j]));
    for (size_t i = 0; i < n; i++)
        for (size_t j = i + 1; j < n; j++)
            res[i].push_back(res[j][i]);
    return res;
}

bool
gaussian_solve(Mat m, Mat res, Mat *out)
{
    int rows_m = (int)m.size();
    for (int i = rows_m - 1; i >= 0; i--) {
        // Find a pivot (the first largest) and swap the corresponding rows
        int j = 0;
        double best = -1.;
        for (int k = 0; k <= i; k++)
            if (std::fabs(m[k][i]) > best) {
                best = std::fabs(m[k][i]);
                j = k;
            }
        if (i != j) {
            std::swap(m[i], m[j]);
            std::swap(res[i], res[j]);
        }
        // Scale the i-th row (and drop last column)
        if (std::fabs(m[i][i]) < 1e-10)
            return false;
        double recipr = 1. / m[i][i];
        std::vector<double> m_i(m[i].begin(), m[i].begin() + i);
        for (double &v : m_i)
            v *= recipr;
        m[i] = m_i;
        for (double &v : res[i])
            v *= recipr;
        const std::vector<double> res_i = res[i];
        // Zero-out the last column in rows prior to i, and remove it
        for (int jj = 0; jj < i; jj++) {
            double c = m[jj][i];
            std::vector<double> nm(i);
            for (int k = 0; k < i; k++)
                nm[k] = m[jj][k] - c * m_i[k];
            m[jj] = nm;
            for (size_t k = 0; k < res[jj].size(); k++)
                res[jj][k] = res[jj][k] - c * res_i[k];
        }
    }
    // Solve the system with the lower-triangular matrix
    Mat rest = mat_transp(res);
    for (auto &rest_k : rest)
        for (int i = 1; i < rows_m; i++) {
            std::vector<double> head(rest_k.begin(), rest_k.begin() + i);
            rest_k[i] -= dot(m[i], head);
        }
    *out = mat_transp(rest);
    return true;
}

/****************************************************************
 * shaper_defs.py
 ****************************************************************/

constexpr double SHAPER_VIBRATION_REDUCTION = 20.;
constexpr double DEFAULT_DAMPING_RATIO = 0.1;

struct InputShaperCfg {
    const char *name;
    double min_freq, max_damping_ratio;
};

const InputShaperCfg INPUT_SHAPERS[] = {
    {"zv", 21., 0.99},       {"mzv", 23., 0.99},
    {"zvd", 29., 0.99},      {"ei", 29., 0.4},
    {"2hump_ei", 39., 0.3},  {"3hump_ei", 48., 0.2},
};

bool
is_word(char c)
{
    return std::isalnum((unsigned char)c) || c == '_';
}

// re.match(r"(\w+)\s*\((.*)\)$", name): the name and the text in the
// parentheses, or false when it does not match
bool
split_shaper_name(const std::string &s, std::string *name, std::string *args)
{
    size_t p = 0;
    while (p < s.size() && is_word(s[p]))
        p++;
    if (!p)
        return false;
    size_t q = p;
    while (q < s.size() && std::isspace((unsigned char)s[q]))
        q++;
    if (q >= s.size() || s[q] != '(' || s.back() != ')' || s.size() < q + 2)
        return false;
    *name = s.substr(0, p);
    *args = s.substr(q + 1, s.size() - q - 2);
    return true;
}

const InputShaperCfg *
get_shaper_cfg(std::string shaper_name)
{
    std::string n, a;
    if (split_shaper_name(shaper_name, &n, &a))
        shaper_name = n;
    for (const auto &s : INPUT_SHAPERS)
        if (shaper_name == s.name)
            return &s;
    return nullptr;
}

// A shaper argument: int unless it has a '.' (parse_val)
struct ShaperArg {
    std::string key, text;
    double value;
};

bool
is_num_char(char c)
{
    return std::isdigit((unsigned char)c) || c == '.';
}

// re.findall(r"(?:(\w+)\s*=\s*)?\s*([\d.]+)", args)
std::vector<ShaperArg>
find_args(const std::string &s)
{
    std::vector<ShaperArg> out;
    auto skip_ws = [&](size_t p) {
        while (p < s.size() && std::isspace((unsigned char)s[p]))
            p++;
        return p;
    };
    auto num_at = [&](size_t p, size_t *end) {
        size_t e = p;
        while (e < s.size() && is_num_char(s[e]))
            e++;
        *end = e;
        return e > p;
    };
    size_t pos = 0;
    while (pos < s.size()) {
        size_t e;
        bool matched = false;
        // With the "key =" group (\w+ is greedy; a shorter key cannot be
        // followed by '=')
        size_t kw = pos;
        while (kw < s.size() && is_word(s[kw]))
            kw++;
        if (kw > pos) {
            size_t q = skip_ws(kw);
            if (q < s.size() && s[q] == '=') {
                size_t r = skip_ws(q + 1);
                if (num_at(r, &e)) {
                    out.push_back({s.substr(pos, kw - pos),
                                   s.substr(r, e - r), 0.});
                    pos = e;
                    matched = true;
                }
            }
        }
        if (!matched) {
            size_t r = skip_ws(pos);
            if (num_at(r, &e)) {
                out.push_back({"", s.substr(r, e - r), 0.});
                pos = e;
                matched = true;
            }
        }
        if (!matched)
            pos++;
    }
    return out;
}

using Pulses = std::pair<std::vector<double>, std::vector<double>>; // A, T

Pulses
get_zv_shaper(double shaper_freq, double damping_ratio)
{
    double df = std::sqrt(1. - std::pow(damping_ratio, 2));
    double K = std::exp(-damping_ratio * M_PI / df);
    double t_d = 1. / (shaper_freq * df);
    return {{1., K}, {0., .5 * t_d}};
}

Pulses
get_zvd_shaper(double shaper_freq, double damping_ratio)
{
    double df = std::sqrt(1. - std::pow(damping_ratio, 2));
    double K = std::exp(-damping_ratio * M_PI / df);
    double t_d = 1. / (shaper_freq * df);
    return {{1., 2. * K, std::pow(K, 2)}, {0., .5 * t_d, t_d}};
}

bool
get_mzv_coeffs(int n, double t, Pulses *out, std::string *err)
{
    char buf[128];
    if (n < 3) {
        snprintf(buf, sizeof(buf), "Too small n=%d, must be at least 3", n);
        *err = buf;
        return false;
    }
    if (n <= 2 * t + 1 + 1e-7) {
        snprintf(buf, sizeof(buf),
                 "Too large t=%.6f for n=%d, must be less than %.6f", t, n,
                 0.5 * (n - 1));
        *err = buf;
        return false;
    }
    // Projected shaper duration with n -> infinity for computing zeros
    double tau = t * (n - 2.) / (n - 2. * t - 1.);
    std::vector<double> T(n);
    for (int i = 0; i < n; i++)
        T[i] = i * t / (n - 1.);
    Mat M = {std::vector<double>(n, 1.)};
    std::vector<double> F = {1.};
    for (int i = 0; i < n - 1; i++) {
        std::vector<double> c(n), s(n);
        for (int j = 0; j < n; j++) {
            double w = 2. * M_PI * (1. + i / tau) * T[j];
            c[j] = std::cos(w);
            s[j] = std::sin(w);
        }
        M.push_back(c);
        M.push_back(s);
        F.push_back(0.);
        F.push_back(0.);
    }
    // pseudo_inverse(M)
    Mat mt = mat_transp(M);
    Mat M_inv;
    if (!gaussian_solve(mat_mul_transp(mt), mt, &M_inv)) {
        snprintf(buf, sizeof(buf), "Ill-formed shaper with n=%d, t=%.6f", n,
                 t);
        *err = buf;
        return false;
    }
    // mat_mat_mul([F], mat_transp(M_inv))[0]
    std::vector<double> A(n);
    for (int j = 0; j < n; j++)
        A[j] = dot(F, M_inv[j]);
    for (double a : A)
        if (a < -0.00001) {
            snprintf(buf, sizeof(buf),
                     "Negative-valued shaper with n=%d, t=%.6f", n, t);
            *err = buf;
            return false;
        }
    *out = {A, T};
    return true;
}

bool
get_mzv_shaper(double shaper_freq, double damping_ratio, int n, double t,
               double tau, Pulses *out, std::string *err)
{
    if (!tau && !t)
        t = 0.75;
    else if (tau)
        // Infer total shaper duration from a projected shaper duration
        t = tau * (n - 1.) / (n + 2. * tau - 2.);
    if (!get_mzv_coeffs(n, t, out, err))
        return false;
    auto &A = out->first;
    auto &T = out->second;
    // Apply damping
    double df = std::sqrt(1. - std::pow(damping_ratio, 2));
    double K = std::exp(-2. * t * damping_ratio * M_PI / ((n - 1.) * df));
    double t_d = 1. / (shaper_freq * df);
    double Kp = K;
    for (int i = 1; i < n; i++) {
        T[i] *= t_d;
        A[i] *= Kp;
        Kp *= K;
    }
    return true;
}

Pulses
get_ei_shaper(double shaper_freq, double damping_ratio, double v_tol)
{
    double df = std::sqrt(1. - std::pow(damping_ratio, 2));
    double t_d = 1. / (shaper_freq * df);
    double dr = damping_ratio;
    double a1 = (0.24968 + 0.24961 * v_tol)
        + ((0.80008 + 1.23328 * v_tol) + (0.49599 + 3.17316 * v_tol) * dr) * dr;
    double a3 = (0.25149 + 0.21474 * v_tol)
        + ((-0.83249 + 1.41498 * v_tol) + (0.85181 - 4.90094 * v_tol) * dr) * dr;
    double a2 = 1. - a1 - a3;
    double t2 = 0.4999 + (((0.46159 + 8.57843 * v_tol) * v_tol)
                          + (((4.26169 - 108.644 * v_tol) * v_tol)
                             + ((1.75601 + 336.989 * v_tol) * v_tol) * dr)
                            * dr) * dr;
    return {{a1, a2, a3}, {0., t2 * t_d, t_d}};
}

Pulses
shaper_from_expansion_coeffs(double shaper_freq, double damping_ratio,
                             const std::vector<std::vector<double>> &t,
                             const std::vector<std::vector<double>> &a)
{
    double tau = 1. / shaper_freq;
    Pulses r;
    size_t n = a.size(), k = a[0].size();
    for (size_t i = 0; i < n; i++) {
        double u = t[i][k - 1], v = a[i][k - 1];
        for (size_t j = 0; j < k - 1; j++) {
            u = u * damping_ratio + t[i][k - j - 2];
            v = v * damping_ratio + a[i][k - j - 2];
        }
        r.second.push_back(u * tau);
        r.first.push_back(v);
    }
    return r;
}

Pulses
get_2hump_ei_shaper(double shaper_freq, double damping_ratio)
{
    return shaper_from_expansion_coeffs(
        shaper_freq, damping_ratio,
        {{0., 0., 0., 0.},
         {0.49890, 0.16270, -0.54262, 6.16180},
         {0.99748, 0.18382, -1.58270, 8.17120},
         {1.49920, -0.09297, -0.28338, 1.85710}},
        {{0.16054, 0.76699, 2.26560, -1.22750},
         {0.33911, 0.45081, -2.58080, 1.73650},
         {0.34089, -0.61533, -0.68765, 0.42261},
         {0.15997, -0.60246, 1.00280, -0.93145}});
}

Pulses
get_3hump_ei_shaper(double shaper_freq, double damping_ratio)
{
    return shaper_from_expansion_coeffs(
        shaper_freq, damping_ratio,
        {{0., 0., 0., 0.},
         {0.49974, 0.23834, 0.44559, 12.4720},
         {0.99849, 0.29808, -2.36460, 23.3990},
         {1.49870, 0.10306, -2.01390, 17.0320},
         {1.99960, -0.28231, 0.61536, 5.40450}},
        {{0.11275, 0.76632, 3.29160, -1.44380},
         {0.23698, 0.61164, -2.57850, 4.85220},
         {0.30008, -0.19062, -2.14560, 0.13744},
         {0.23775, -0.73297, 0.46885, -2.08650},
         {0.11244, -0.45439, 0.96382, -1.46000}});
}

// shaper_defs.init_shaper().  A ShaperError comes back as "Failed to
// initialize shaper: ..."; arguments a shaper does not take, which are a
// Python TypeError there, get a similar text.
bool
init_shaper(std::string shaper_name, double shaper_freq, double damping_ratio,
            Pulses *out, std::string *err)
{
    std::vector<ShaperArg> args;
    std::string n, a;
    if (split_shaper_name(shaper_name, &n, &a)) {
        shaper_name = n;
        args = find_args(a);
        bool named = false, unnamed = false;
        for (auto &x : args) {
            char *end;
            x.value = std::strtod(x.text.c_str(), &end);
            if (*end || std::count(x.text.begin(), x.text.end(), '.') > 1) {
                *err = "could not convert string to float: '" + x.text + "'";
                return false;
            }
            (x.key.empty() ? unnamed : named) = true;
        }
        if (named && unnamed) {
            *err = "Failed to initialize shaper: Mixing named and non-named"
                   " shaper parameters is not supported";
            return false;
        }
    }
    // Arguments of the init function after (shaper_freq, damping_ratio)
    auto bind = [&](const std::vector<std::string> &names,
                    std::vector<const ShaperArg *> *vals) {
        vals->assign(names.size(), nullptr);
        size_t pi = 0;
        for (const auto &x : args) {
            size_t idx;
            if (x.key.empty()) {
                idx = pi++;
            } else {
                idx = std::find(names.begin(), names.end(), x.key)
                      - names.begin();
                if (idx == names.size()) {
                    *err = "get_" + shaper_name + "_shaper() got an"
                           " unexpected keyword argument '" + x.key + "'";
                    return false;
                }
            }
            if (idx >= names.size()) {
                *err = "get_" + shaper_name + "_shaper() takes too many"
                       " arguments";
                return false;
            }
            (*vals)[idx] = &x;
        }
        return true;
    };
    std::vector<const ShaperArg *> v;
    if (shaper_name == "zv" || shaper_name == "zvd"
        || shaper_name == "2hump_ei" || shaper_name == "3hump_ei") {
        if (!bind({}, &v))
            return false;
        if (shaper_name == "zv")
            *out = get_zv_shaper(shaper_freq, damping_ratio);
        else if (shaper_name == "zvd")
            *out = get_zvd_shaper(shaper_freq, damping_ratio);
        else if (shaper_name == "2hump_ei")
            *out = get_2hump_ei_shaper(shaper_freq, damping_ratio);
        else
            *out = get_3hump_ei_shaper(shaper_freq, damping_ratio);
        return true;
    }
    if (shaper_name == "mzv") {
        if (!bind({"n", "t", "tau"}, &v))
            return false;
        int nn = v[0] ? (int)v[0]->value : 3;
        double t = v[1] ? v[1]->value : 0., tau = v[2] ? v[2]->value : 0.;
        std::string ierr;
        if (!get_mzv_shaper(shaper_freq, damping_ratio, nn, t, tau, out,
                            &ierr)) {
            *err = "Failed to initialize shaper: " + ierr;
            return false;
        }
        return true;
    }
    if (shaper_name == "ei") {
        if (!bind({"v_tol"}, &v))
            return false;
        double v_tol = v[0] ? v[0]->value : 1. / SHAPER_VIBRATION_REDUCTION;
        *out = get_ei_shaper(shaper_freq, damping_ratio, v_tol);
        return true;
    }
    *out = Pulses(); // not a known shaper: None
    return true;
}

// InputShaperParams.get_shaper(): the pulses of the given parameters, each
// falling back to the current one when 0 / not given; none when the
// current frequency is 0
template <class P>
bool
get_shaper(const P &p, const std::string *shaper_type, double shaper_freq,
           double damping_ratio, Pulses *out, std::string *err)
{
    if (!p.freq) {
        *out = Pulses();
        return true;
    }
    return init_shaper(shaper_type ? *shaper_type : p.type,
                       shaper_freq ? shaper_freq : p.freq,
                       damping_ratio ? damping_ratio : p.damping, out, err);
}

std::string
lower(std::string s)
{
    for (char &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}

} // namespace

bool
Printer::load_input_shaper(ConfigSection sec, std::string *err)
{
    // InputShaper.__init__(): an AxisInputShaper for x, y and z
    std::string def_type = sec.get("shaper_type", "mzv");
    const char axes[3] = {'x', 'y', 'z'};
    for (int i = 0; i < 3; i++) {
        ShaperParams &p = shaper_[i];
        std::string ax(1, axes[i]);
        p.axis = axes[i];
        p.type = sec.get("shaper_type_" + ax, def_type);
        const InputShaperCfg *cfg = get_shaper_cfg(p.type);
        if (!cfg) {
            *err = "Unsupported shaper type: " + p.type;
            return false;
        }
        p.damping = sec.getfloat("damping_ratio_" + ax, DEFAULT_DAMPING_RATIO,
                                 0., cfg->max_damping_ratio);
        p.freq = sec.getfloat("shaper_freq_" + ax, 0., 0.);
        if (config_.has_error())
            return true; // reported by the caller
        // Validate input shaper
        Pulses pl;
        if (!get_shaper(p, nullptr, 0., 0., &pl, err))
            return false;
        p.A = pl.first;
        p.T = pl.second;
    }
    have_input_shaper_ = true;
    return true;
}

bool
Printer::apply_input_shaper(std::string *err)
{
    // InputShaper.connect(): wrap the kinematic steppers (also when no
    // shaper is enabled, so SET_INPUT_SHAPER can turn one on), then
    // _update_input_shaping(error=config_error)
    if (!have_input_shaper_)
        return true;
    for (PrinterStepper *s : kin_steppers()) {
        // _get_input_shaper_stepper_kinematics()
        stepper_kinematics *is_sk = input_shaper_alloc();
        if (input_shaper_set_sk(is_sk, s->kin_sk) < 0) {
            free(is_sk);
            continue;
        }
        s->shaper_sk = is_sk;
    }
    return update_input_shaping(err);
}

bool
Printer::update_input_shaping(std::string *err)
{
    // InputShaper._update_input_shaping()
    if (toolhead_)
        toolhead_->flush_step_generation();
    bool failed[3] = {false, false, false};
    for (PrinterStepper *s : kin_steppers()) {
        if (!s->shaper_sk)
            continue;
        for (int i = 0; i < 3; i++) {
            if (failed[i])
                continue;
            // AxisInputShaper.set_shaper_kinematics()
            ShaperParams &p = shaper_[i];
            if (input_shaper_set_shaper_params(s->shaper_sk, p.axis,
                                               (int)p.A.size(), p.A.data(),
                                               p.T.data()) != 0) {
                // disable_shaping() (the saved pulses are only for
                // enable_shaping(), which nothing here calls)
                p.A.clear();
                p.T.clear();
                input_shaper_set_shaper_params(s->shaper_sk, p.axis, 0,
                                               nullptr, nullptr);
                failed[i] = true;
            }
        }
    }
    mq_->check_step_generation_scan_windows();
    std::string names;
    for (int i = 0; i < 3; i++)
        if (failed[i])
            names += std::string(names.empty() ? "" : ", ") + "shaper_"
                     + shaper_[i].axis;
    if (!names.empty()) {
        *err = "Failed to configure shaper(s) " + names
               + " with given parameters";
        return false;
    }
    return true;
}

void
Printer::register_input_shaper_commands()
{
    if (!have_input_shaper_)
        return;
    gcode_.register_command(
        "SET_INPUT_SHAPER",
        [this](GCodeCommand &g, std::string *err) {
            if (!g.ordered_params().empty()) {
                for (ShaperParams &p : shaper_) {
                    // InputShaperParams.update()
                    char axis = (char)std::toupper((unsigned char)p.axis);
                    std::string ax(1, axis), shaper_type;
                    if (g.has("SHAPER_TYPE")) {
                        if (!g.get("SHAPER_TYPE", &shaper_type, err))
                            return false;
                    } else if (!g.get("SHAPER_TYPE_" + ax, &shaper_type, err,
                                      p.type.c_str())) {
                        return false;
                    }
                    std::string type_l = lower(shaper_type);
                    const InputShaperCfg *cfg = get_shaper_cfg(type_l);
                    if (!cfg) {
                        *err = "Unsupported shaper type: " + shaper_type;
                        return false;
                    }
                    double damping_ratio, shaper_freq;
                    if (!g.get_float("DAMPING_RATIO_" + ax, &damping_ratio,
                                     err, &p.damping, 0.))
                        return false;
                    if (damping_ratio > cfg->max_damping_ratio) {
                        char buf[160];
                        snprintf(buf, sizeof(buf),
                                 "Too high value of damping_ratio=%.3f for"
                                 " shaper %s on axis %c", damping_ratio,
                                 shaper_type.c_str(), axis);
                        *err = buf;
                        return false;
                    }
                    if (!g.get_float("SHAPER_FREQ_" + ax, &shaper_freq, err,
                                     &p.freq, 0.))
                        return false;
                    // Validate input shaper
                    Pulses pl;
                    if (!get_shaper(p, &type_l, shaper_freq, damping_ratio,
                                    &pl, err))
                        return false;
                    p.damping = damping_ratio;
                    p.type = type_l;
                    p.freq = shaper_freq;
                    // AxisInputShaper.update()
                    if (!get_shaper(p, nullptr, 0., 0., &pl, err))
                        return false;
                    p.A = pl.first;
                    p.T = pl.second;
                }
                if (!update_input_shaping(err))
                    return false;
            }
            for (int i = 0; i < 3; i++) {
                const ShaperParams &p = shaper_[i];
                if (i < 2 || !p.A.empty()) {
                    // AxisInputShaper.report()
                    char buf[160];
                    snprintf(buf, sizeof(buf),
                             "shaper_type_%c:%s shaper_freq_%c:%.3f"
                             " damping_ratio_%c:%.6f", p.axis, p.type.c_str(),
                             p.axis, p.freq, p.axis, p.damping);
                    gcode_.respond_info(buf);
                }
            }
            return true;
        },
        "Set cartesian parameters for input shaper");
}

} // namespace kl
