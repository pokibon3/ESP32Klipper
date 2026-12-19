// Input shaper: extras/input_shaper.py and extras/shaper_defs.py.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "klippy/printer.hpp"
#include "printer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "klippy_lite/platform.hpp"

namespace kl {

bool
Printer::calc_shaper(ShaperParams &p, std::string *err)
{
    // extras/shaper_defs.py
    double df = std::sqrt(1. - p.damping * p.damping);
    double t_d = 1. / (p.freq * df);
    if (p.type == "zv") {
        double K = std::exp(-p.damping * M_PI / df);
        p.n = 2;
        p.A[0] = 1.; p.A[1] = K;
        p.T[0] = 0.; p.T[1] = .5 * t_d;
    } else if (p.type == "zvd") {
        double K = std::exp(-p.damping * M_PI / df);
        p.n = 3;
        p.A[0] = 1.; p.A[1] = 2. * K; p.A[2] = K * K;
        p.T[0] = 0.; p.T[1] = .5 * t_d; p.T[2] = t_d;
    } else if (p.type == "mzv") {
        // get_mzv_shaper(n=3, t=0.75): least squares solve of M A = F
        const int n = 3;
        const double t = 0.75;
        double tau = t * (n - 2.) / (n - 2. * t - 1.);
        double T[n], M[5][n], F[5] = {1., 0., 0., 0., 0.};
        for (int i = 0; i < n; i++)
            T[i] = i * t / (n - 1.);
        for (int j = 0; j < n; j++)
            M[0][j] = 1.;
        for (int i = 0; i < n - 1; i++)
            for (int j = 0; j < n; j++) {
                double w = 2. * M_PI * (1. + i / tau) * T[j];
                M[1 + 2 * i][j] = std::cos(w);
                M[2 + 2 * i][j] = std::sin(w);
            }
        // Normal equations (M^T M) A = M^T F
        double N[n][n + 1] = {};
        for (int a = 0; a < n; a++) {
            for (int b = 0; b < n; b++)
                for (int r = 0; r < 5; r++)
                    N[a][b] += M[r][a] * M[r][b];
            for (int r = 0; r < 5; r++)
                N[a][n] += M[r][a] * F[r];
        }
        for (int c = 0; c < n; c++) {
            int piv = c;
            for (int r = c + 1; r < n; r++)
                if (std::fabs(N[r][c]) > std::fabs(N[piv][c]))
                    piv = r;
            for (int k = 0; k <= n; k++)
                std::swap(N[c][k], N[piv][k]);
            for (int r = 0; r < n; r++) {
                if (r == c)
                    continue;
                double f = N[r][c] / N[c][c];
                for (int k = c; k <= n; k++)
                    N[r][k] -= f * N[c][k];
            }
        }
        double K = std::exp(-2. * t * p.damping * M_PI / ((n - 1.) * df));
        double Kp = K;
        p.n = n;
        for (int i = 0; i < n; i++) {
            p.A[i] = N[i][n] / N[i][i];
            p.T[i] = T[i];
        }
        for (int i = 1; i < n; i++) {
            p.T[i] *= t_d;
            p.A[i] *= Kp;
            Kp *= K;
        }
    } else if (p.type == "ei") {
        const double v_tol = 1. / 20., dr = p.damping;
        double a1 = (0.24968 + 0.24961 * v_tol)
            + ((0.80008 + 1.23328 * v_tol) + (0.49599 + 3.17316 * v_tol) * dr) * dr;
        double a3 = (0.25149 + 0.21474 * v_tol)
            + ((-0.83249 + 1.41498 * v_tol) + (0.85181 - 4.90094 * v_tol) * dr) * dr;
        double a2 = 1. - a1 - a3;
        double t2 = 0.4999 + (((0.46159 + 8.57843 * v_tol) * v_tol)
                              + (((4.26169 - 108.644 * v_tol) * v_tol)
                                 + ((1.75601 + 336.989 * v_tol) * v_tol) * dr)
                                * dr) * dr;
        p.n = 3;
        p.A[0] = a1; p.A[1] = a2; p.A[2] = a3;
        p.T[0] = 0.; p.T[1] = t2 * t_d; p.T[2] = t_d;
    } else {
        *err = "Unsupported shaper type: " + p.type;
        return false;
    }
    return true;
}

bool
Printer::load_input_shaper(ConfigSection sec, std::string *err)
{
    // extras/input_shaper.py InputShaperParams
    std::string def_type = sec.get("shaper_type", "mzv");
    const char *axes[2] = {"x", "y"};
    for (int i = 0; i < 2; i++) {
        ShaperParams &p = shaper_[i];
        std::string ax = axes[i];
        p.type = sec.get("shaper_type_" + ax, def_type);
        p.damping = sec.getfloat("damping_ratio_" + ax, 0.1, 0., 0.99);
        p.freq = sec.getfloat("shaper_freq_" + ax, 0., 0.);
        if (p.freq > 0. && !calc_shaper(p, err))
            return false;
        if (p.freq > 0.)
            have_shaper_ = true;
    }
    return true;
}

void
Printer::apply_input_shaper()
{
    // input_shaper.py _get_input_shaper_stepper_kinematics()
    if (!have_shaper_)
        return;
    for (PrinterStepper *s : kin_steppers()) {
        stepper_kinematics *is_sk = input_shaper_alloc();
        if (input_shaper_set_sk(is_sk, s->kin_sk) < 0) {
            free(is_sk);
            continue; // stepper not moved by x or y
        }
        s->shaper_sk = is_sk;
        for (int i = 0; i < 2; i++) {
            ShaperParams &p = shaper_[i];
            input_shaper_set_shaper_params(is_sk, i ? 'y' : 'x',
                                           p.freq > 0. ? p.n : 0, p.A, p.T);
        }
    }
}

} // namespace kl
