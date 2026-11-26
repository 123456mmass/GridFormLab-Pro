# GridFormLab-Pro

Next-generation **C++17/OpenMP DAE simulation core + interactive Web Research Platform** for large-scale hybrid Synchronous Generator (SG) and Dual-Mode Inverter-Based Resource (GFL/GFM IBR) power systems.

---

## Key Capabilities

1. **High-Performance C++17 / OpenMP DAE Core (`src/`, `include/`):**
   - **IEEE 118-Bus 3-Area Hybrid Benchmark (`cases/ieee118_hybrid`)**: 118 buses, 186 branches, 15 Kundur 6th-order SGs with PSS + 15 Dual-Mode IBRs with LVRT, accelerated with thresholded OpenMP LU (`n ≥ 256`) while keeping 9/14/39-bus benchmarks bit-exact (`0.0e+00`).
   - **IEEE PSS1A Power System Stabilizer (`sg_kundur6_pss`)**: 3-state washout + dual lead-lag damping stabilizer wired into Kundur6 AVR excitation.
   - **IEEE 2800 LVRT / Fault Ride-Through (`ibr_dual`)**: Voltage-dependent dynamic capacitive reactive-current support (`k_qv`) with Q-priority circular current limiting.
   - **Exact Schur-Reduced State-Matrix Export (`A_ss`)** via C ABI (`gfl_session_export_state_matrix_json`) for modal & participation-factor analysis.
   - **6 Power Flow Solvers** (`newton_raphson`, `damped_newton`, `gauss_seidel`, `fast_decoupled_xb`, `fast_decoupled_bx`, `dc_power_flow`) and **6 Implicit DAE Integrators** (`trapezoidal`, `trbdf2`, `backward_euler`, `bdf2`, `implicit_midpoint`, `adaptive_trapezoidal`).

2. **Multi-Algorithm Real-DAE Optimization Studio (`/optimizer`):**
   - Evaluates **every candidate on the real C++17 DAE engine in parallel across all CPU threads** (Pure NumPy, zero external optimizer libraries).
   - **SSSA-Guided NSGA-II (Pareto Mode):** Multi-objective Pareto front between **GFM Duty (MVA·s)** and **Frequency/Voltage Severity**, with 1-click transfer of any Pareto point directly into `/simulation`.
   - **Constrained CMA-ES + Deb's Feasibility Rules (Single-Best Mode):** Enforces hard operational constraints (`I_peak ≤ 1.20 pu`, `V_min ≥ 0.90 pu`, `ζ_min ≥ 5%`) with live Convergence plot and Before-vs-After KPI table.
   - **Parallel Batch GP-EI Bayesian Optimization (Pure NumPy Matérn-5/2 + Kriging Believer):** Built-in head-to-head real-DAE benchmark.
   - Tunes both switching policies (`γ_on, γ_off, dwell_on, dwell_off, w_V, w_f, w_RoCoF, w_RoCoV`) and converter/stabilizer gains (`M, D_v, k_Q, K_pss, k_qv`).

3. **Small-Signal Eigenvalue & Participation Factor Lab (`/sssa`):**
   - Interactive complex s-plane (`σ ± jω`) with **5% and 10% damping ratio cones** and unstable right-half-plane shading.
   - Click any eigenvalue to inspect **Device & State Participation Factors** and **Mode Shape Phasor Compass**.
   - Multi-core parallel **Root-Locus Sweep** across grid impedance (`k_z`) or discrete GFM recruitment count with live interactive slider.

4. **Automated N-1 Contingency & Critical Clearing Time Scanner (`/contingency`):**
   - Parallel multi-core screening of all online **SG Trips**, all **non-islanding N-1 transmission line outages** (BFS connectivity guard), and **per-bus 3-phase fault binary-search CCT**.
   - Live **SLD Risk Heatmap** comparing Adaptive vs. Fixed-GFL survival rates with 1-click jump into `/simulation`.

5. **Live SLD Heatmap & Automated IEEE LaTeX / 300-DPI Exporter:**
   - Real-time bus voltage (`|V|`), frequency (`f`), and contingency risk heatmaps + directional AC active-power flow arrows (`P_ij`) directly on the Single-Line Diagram.
   - 1-click IEEE Transactions `booktabs` `.tex` table export across `/simulation`, `/sssa`, `/optimizer`, and `/contingency`, plus SVG / 300-DPI PNG figure export.

---

## Quick Start

### Windows
Double-click **`start_web.bat`** or run:
```powershell
.\scripts\start_web.ps1
```

### macOS / Linux
```bash
chmod +x scripts/start_web.sh
./scripts/start_web.sh
```

---

## Build & Verification Commands

```powershell
# 1. Build C++17/OpenMP Core & Run All 8 CTests
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# 2. Run Python Backend & Pro Engine Tests
python -m pytest tests/python -v -k "not legacy_parity and not gfm_gfl_ratio"

# 3. Typecheck & Build Next.js Frontend
cd frontend
npm ci
npx tsc --noEmit
npm run build
```
