/* SSE floating point benchmark: n-body (double), Mandelbrot (double), a float mixer/filter (float, vectorised) */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
static double nbody(int steps)
{
    static double p[5][3] = {{0,0,0},{4.84,-1.16,-0.10},{8.34,4.12,-0.40},{12.89,-15.11,-0.22},{15.37,-25.91,0.17}};
    static double v[5][3] = {{0,0,0},{0.606,2.81,-0.02},{-1.01,1.82,0.008},{1.08,0.868,-0.01},{0.979,0.594,-0.034}};
    static const double m[5] = {39.47, 0.037, 0.011, 0.0017, 0.002};
    double e = 0;
    for (int s = 0; s < steps; s++) {
        for (int i = 0; i < 5; i++) for (int j = i + 1; j < 5; j++) {
            double dx = p[i][0] - p[j][0], dy = p[i][1] - p[j][1], dz = p[i][2] - p[j][2];
            double d2 = dx * dx + dy * dy + dz * dz, mag = 0.01 / (d2 * sqrt(d2));
            v[i][0] -= dx * m[j] * mag; v[i][1] -= dy * m[j] * mag; v[i][2] -= dz * m[j] * mag;
            v[j][0] += dx * m[i] * mag; v[j][1] += dy * m[i] * mag; v[j][2] += dz * m[i] * mag;
        }
        for (int i = 0; i < 5; i++) for (int k = 0; k < 3; k++) p[i][k] += 0.01 * v[i][k];
    }
    for (int i = 0; i < 5; i++) e += 0.5 * m[i] * (v[i][0] * v[i][0] + v[i][1] * v[i][1] + v[i][2] * v[i][2]);
    return e;
}
static int mandel(int w, int h, int maxit)
{
    int total = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        double cr = -2.0 + 3.0 * x / w, ci = -1.0 + 2.0 * y / h, zr = 0, zi = 0; int it = 0;
        while (it < maxit && zr * zr + zi * zi < 4.0) { double t = zr * zr - zi * zi + cr; zi = 2 * zr * zi + ci; zr = t; it++; }
        total += it;
    }
    return total;
}
static float mixer(int rounds)
{
    static float a[4096], b[4096], o[4096];
    float acc = 0, z = 0;
    for (int i = 0; i < 4096; i++) { a[i] = (float)((i * 37) % 201 - 100) / 100.0f; b[i] = (float)((i * 91) % 157 - 78) / 78.0f; }
    for (int r = 0; r < rounds; r++) {
        float g = 0.5f + (float)(r & 7) * 0.05f;
        for (int i = 0; i < 4096; i++) { float t = a[i] * g + b[i] * (1.0f - g); t = t > 1.0f ? 1.0f : t < -1.0f ? -1.0f : t; o[i] = t; }
        for (int i = 0; i < 4096; i++) { z = z * 0.99f + o[i] * 0.01f; acc += z; }
        a[r & 4095] = o[(r * 7) & 4095];
    }
    return acc;
}
int main(int argc, char **argv)
{
    int k = argc > 1 ? atoi(argv[1]) : 0;
    if (k == 0 || k == 1) printf("nbody %.9f\n", nbody(1500000));
    if (k == 0 || k == 2) printf("mandel %d\n", mandel(640, 400, 300));
    if (k == 0 || k == 3) printf("mixer %.4f\n", (double)mixer(3000));
    return 0;
}
