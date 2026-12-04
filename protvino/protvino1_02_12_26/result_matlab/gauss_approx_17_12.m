%% Аппроксимация суммой n гауссов по всем точкам и по >10%
clear; clc; close all;

%% ========== ДАННЫЕ ==========
y = [
251
264
266
255
256
270
255
268
264
236
272
272
261
278
264
275
274
275
285
283
279
290
293
293
294
288
290
308
311
313
304
308
329
317
346
338
344
356
377
371
385
404
423
463
489
571
639
824
1010
1380
2455
5338
11964
25309
41718
48500
42926
26689
13792
5821
2511
1418
983
750
643
551
494
450
421
412
389
372
372
339
346
327
333
334
325
306
314
311
300
300
294
301
299
284
286
282
282
280
285
289
270
266
279
259
256
251
260
250
259
255
252
239
245
234
246
243
226
244
241
231
241
230
232
236
248
247
240
239
240
253
253
238
250
237
];

%% ========== НАСТРОЙКИ ==========
x1 = 2.42;
x2 = 4.84;
N  = 128;
N_fit = 5000;         % <<< количество точек аппроксимации (для отрисовки)
n_gauss  = 2;        % 1..5 — порядок гаусса
thr_frac = 0.05;

%% ========== ОСЬ X ==========
y = y(:);  y = y(1:min(N,end));  N = numel(y);
dx = x2 - x1;
x  = x1 + (0:N-1)' * dx;
x_fit = linspace(x(1), x(end), N_fit)';

%% ========== МОДЕЛЬ ==========
sumGauss = @(p, xx) local_sum_gauss(p, xx, n_gauss);

%% ========== ОПЦИИ ==========
options = optimoptions('lsqcurvefit', ...
    'Algorithm', 'levenberg-marquardt', ...
    'Display', 'off', ...
    'MaxFunctionEvaluations', 3e4, ...
    'MaxIterations', 3e4, ...
    'FunctionTolerance', 1e-10, ...
    'StepTolerance', 1e-10);

%% ========== ПОДГОНКИ ==========
p_all = local_multi_fit(sumGauss, x, y, n_gauss, options);
y_fit_all = sumGauss(p_all, x_fit);

thr_val = thr_frac * max(y);
mask    = y > thr_val;
x_thr   = x(mask);
y_thr   = y(mask);

if numel(x_thr) < 3*n_gauss
    warning('Точек выше порога слишком мало для порядка %d — уменьшите n_gauss.', n_gauss);
end

p_thr = local_multi_fit(sumGauss, x_thr, y_thr, n_gauss, options);
y_fit_thr = sumGauss(p_thr, x_fit);

%% ========== ЦТ, СИГМА, FWHM ==========
% Данные (для справки, график 1)
[com_all, sig_all] = local_com_sigma(x, y, 0);
[com_thr, sig_thr] = local_com_sigma(x, y, thr_frac);
[fw_all] = local_fwhm(x, y, 0);
[fw_thr] = local_fwhm(x, y, thr_frac);

% Синяя кривая — по ВСЕМ точкам аппроксимации
[c1_all, s1_all] = local_com_sigma(x_fit, y_fit_all, 0);
fw1_all = local_fwhm(x_fit, y_fit_all, 0);

% Красная кривая — ТОЛЬКО выше порога (порог от максимума красной кривой)
[c2_thr, s2_thr] = local_com_sigma(x_fit, y_fit_thr, thr_frac);
fw2_thr = local_fwhm(x_fit, y_fit_thr, thr_frac);

thr1 = thr_frac * max(y);
thr2 = thr_frac * max(y_fit_thr);

%% ========== КОНСОЛЬ ==========
fprintf('\n==================================================\n');
fprintf('ГРАФИК 1 — ДАННЫЕ (НЕ АППРОКСИМАЦИЯ)\n');
fprintf('  Количество точек данных: %d\n', N);
fprintf('  Все точки:   ЦТ = %.4f мм,  sigma = %.4f мм\n', com_all, sig_all);
fprintf('  >%.0f%%:       ЦТ = %.4f мм,  sigma = %.4f мм\n', thr_frac*100, com_thr, sig_thr);
fprintf('\n==================================================\n');
fprintf('ГРАФИК 2 — АППРОКСИМАЦИЯ (порядок гаусса: %d)\n', n_gauss);
fprintf('  Количество точек аппроксимации (N_fit): %d\n', N_fit);
fprintf('  Точек данных для подгонки "по всем":    %d\n', numel(x));
fprintf('  Точек данных для подгонки ">%.0f%%":      %d\n', thr_frac*100, numel(x_thr));
fprintf('--------------------------------------------------\n');
fprintf('--------------------------------------------------\n');
fprintf('  ПОДГОНКА 1 (синяя, по всем точкам):\n');
for k = 1:n_gauss
    i = (k-1)*3+1;
    fprintf('    Гаусс %d: a=%.4f, b=%.4f мм, c=%.4f мм\n', k, p_all(i), p_all(i+1), p_all(i+2));
end
fprintf('    ЦТ = %.4f мм,  sigma = %.4f мм,  FWHM = %.4f мм\n', c1_all, s1_all, fw1_all);
fprintf('--------------------------------------------------\n');
fprintf('  ПОДГОНКА 2 (красная, только >%.0f%%):\n', thr_frac*100);
for k = 1:n_gauss
    i = (k-1)*3+1;
    fprintf('    Гаусс %d: a=%.4f, b=%.4f мм, c=%.4f мм\n', k, p_thr(i), p_thr(i+1), p_thr(i+2));
end
fprintf('    ЦТ = %.4f мм,  sigma = %.4f мм,  FWHM = %.4f мм\n', c2_thr, s2_thr, fw2_thr);

%% ========== ГРАФИК 1: ДАННЫЕ ==========
figure('Color','w','Position',[60 60 1000 600]); hold on; grid on;
plot(x, y, 'ko', 'MarkerFaceColor','k', 'MarkerSize',5);
local_draw_lines(com_all, sig_all, com_thr, sig_thr, x, thr1);
xlabel('x, мм'); ylabel('Амплитуда');
title(sprintf('График 1: данные (%d точек), порог %.0f%%', N, thr_frac*100));
legend({'Данные', ...
    sprintf('ЦТ = %.3f', com_all), ...
    sprintf('ЦТ-\\sigma = %.3f', com_all-sig_all), ...
    sprintf('ЦТ+\\sigma = %.3f', com_all+sig_all), ...
    sprintf('ЦТ_{>%.0f%%} = %.3f', thr_frac*100, com_thr), ...
    sprintf('ЦТ_{>%.0f%%}-\\sigma = %.3f', thr_frac*100, com_thr-sig_thr), ...
    sprintf('ЦТ_{>%.0f%%}+\\sigma = %.3f', thr_frac*100, com_thr+sig_thr), ...
    sprintf('Порог %.0f%%', thr_frac*100)}, ...
    'Location','best', 'FontSize',8);
hold off;

%% ========== ГРАФИК 2: ДВЕ ПОДГОНКИ ==========
figure('Color','w','Position',[100 100 1000 600]); hold on; grid on;
plot(x, y, 'ko', 'MarkerFaceColor','k', 'MarkerSize',5);
plot(x_fit, y_fit_all, 'b-', 'LineWidth', 2);
plot(x_fit, y_fit_thr, 'r-', 'LineWidth', 2);

yl = ylim;
% синие линии — по всем точкам
plot([c1_all c1_all], yl, 'b-',  'LineWidth', 1.8);
plot([c1_all-s1_all c1_all-s1_all], yl, 'b--', 'LineWidth', 1.3);
plot([c1_all+s1_all c1_all+s1_all], yl, 'b--', 'LineWidth', 1.3);
% красные линии — только >порога
plot([c2_thr c2_thr], yl, 'r-',  'LineWidth', 1.8);
plot([c2_thr-s2_thr c2_thr-s2_thr], yl, 'r--', 'LineWidth', 1.3);
plot([c2_thr+s2_thr c2_thr+s2_thr], yl, 'r--', 'LineWidth', 1.3);
% порог
plot([x(1) x(end)], [thr1 thr1], 'k:', 'LineWidth', 1);

xlabel('x, мм'); ylabel('Амплитуда');
title(sprintf('График 2: N_{fit}=%d, сумма %d гауссов', N_fit, n_gauss));
legend({'Данные', ...
    sprintf('По всем: %d гауссов (FWHM=%.3f)', n_gauss, fw1_all), ...
    sprintf('По >%.0f%%: %d гауссов (FWHM=%.3f)', thr_frac*100, n_gauss, fw2_thr), ...
    sprintf('ЦТ_{все} = %.3f', c1_all), ...
    sprintf('ЦТ_{все}-\\sigma = %.3f', c1_all-s1_all), ...
    sprintf('ЦТ_{все}+\\sigma = %.3f', c1_all+s1_all), ...
    sprintf('ЦТ_{>%.0f%%} = %.3f', thr_frac*100, c2_thr), ...
    sprintf('ЦТ_{>%.0f%%}-\\sigma = %.3f', thr_frac*100, c2_thr-s2_thr), ...
    sprintf('ЦТ_{>%.0f%%}+\\sigma = %.3f', thr_frac*100, c2_thr+s2_thr), ...
    sprintf('Порог %.0f%%', thr_frac*100)}, ...
    'Location','best', 'FontSize',8);
hold off;

%% ========== ЛОКАЛЬНЫЕ ФУНКЦИИ ==========
function yv = local_sum_gauss(p, xx, n)
    yv = zeros(size(xx));
    for k = 1:n
        i = (k-1)*3+1;
        a = p(i); b = p(i+1); c = p(i+2);
        if c <= 0 || ~isfinite(c), continue; end
        yv = yv + a * exp(-((xx - b)/c).^2);
    end
end

function p_best = local_multi_fit(model, xd, yd, n, options)
    rng(0);
    x_span = xd(end) - xd(1);
    A_max  = max(yd);
    best_res = inf;  p_best = [];
    for trial = 1:30
        p0 = []; lb = []; ub = [];
        if trial == 1
            centers = linspace(xd(1)+x_span/(n+1), xd(end)-x_span/(n+1), n);
        else
            centers = sort(xd(1) + x_span*rand(1, n));
        end
        for k = 1:n
            a0 = A_max / n * (0.5 + rand);
            c0 = x_span / (4*n) * (0.5 + rand);
            p0 = [p0, a0, centers(k), c0];
            lb = [lb, 0,   xd(1), 1e-2];
            ub = [ub, inf, xd(end), x_span/2];
        end
        try
            if any(~isfinite(model(p0, xd))), continue; end
            [p_try, res] = lsqcurvefit(model, p0, xd, yd, lb, ub, options);
            if any(~isfinite(model(p_try, xd))), continue; end
            if res < best_res
                best_res = res;  p_best = p_try;
            end
        catch
        end
    end
    if isempty(p_best)
        error('Мультистарт: подгонка не удалась (порядок %d).', n);
    end
end

function [com, sig] = local_com_sigma(xx, yy, frac)
    if frac > 0
        m = yy > frac*max(yy);
        xx = xx(m); yy = yy(m);
    end
    if isempty(yy) || sum(yy)==0
        com = NaN; sig = NaN; return;
    end
    com = sum(xx.*yy)/sum(yy);
    sig = sqrt( sum(yy.*(xx-com).^2) / sum(yy) );
end

function local_draw_lines(c_all, s_all, c_thr, s_thr, x, thr)
    yl = ylim;
    plot([c_all c_all], yl, 'b-',  'LineWidth', 1.8);
    plot([c_all-s_all c_all-s_all], yl, 'b--', 'LineWidth', 1.3);
    plot([c_all+s_all c_all+s_all], yl, 'b--', 'LineWidth', 1.3);
    plot([c_thr c_thr], yl, 'r-',  'LineWidth', 1.8);
    plot([c_thr-s_thr c_thr-s_thr], yl, 'r--', 'LineWidth', 1.3);
    plot([c_thr+s_thr c_thr+s_thr], yl, 'r--', 'LineWidth', 1.3);
    plot([x(1) x(end)], [thr thr], 'k:', 'LineWidth', 1);
end
function fw = local_fwhm(xx, yy, frac)
    % FWHM по уровню 50% от максимума (или от порога frac, если frac>0)
    if frac > 0
        m = yy > frac*max(yy);
        xx = xx(m); yy = yy(m);
    end
    if isempty(yy), fw = NaN; return; end
    [ymax, imax] = max(yy);
    half = ymax/2;
    % левая граница
    iL = find(yy(1:imax) <= half, 1, 'last');
    if isempty(iL), xL = xx(1);
    else
        xL = interp1(yy(iL:iL+1), xx(iL:iL+1), half);
    end
    % правая граница
    iR = find(yy(imax:end) <= half, 1, 'first') + imax - 1;
    if isempty(iR), xR = xx(end);
    else
        xR = interp1(yy(iR-1:iR), xx(iR-1:iR), half);
    end
    fw = xR - xL;
end