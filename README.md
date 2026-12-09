# 🌋 Vulkan Starter App

## Лабораторная №1 — основы 3D-графики

В сцене два правильных октаэдра (вариант 2). Версия лабораторной находится в коммите [`Lab 1`](https://github.com/echidnartem/computer-graphics/tree/0f0b23ef72800ef6282a48be76d3fa5d78dc7c90). Для запуска этой версии из корня проекта выполните `.\build_and_run.bat`.

- **Projection** переключает перспективную и ортографическую проекции. Вертикальный FOV в Perspective равен 60°.
- **Object A / Object B** управляют положением, поворотом, масштабом и цветом каждого октаэдра. Кнопка Reset transforms and colors восстанавливает начальные параметры.
- **Animation** управляет движением по орбите с вертикальными колебаниями и вращением. Кнопки Play и Pause запускают и приостанавливают движение. Ползунки Speed, Radius и Amplitude меняют скорость, радиус орбиты и амплитуду колебаний.

Октаэдры используют общие вершинный и индексный буферы с 6 вершинами и 24 индексами. У каждого объекта свой набор дескрипторов с UBO, в котором хранятся матрица `Projection * View * Model` и цвет объекта. Цвета вершин заданы по их локальным координатам. Фрагментный шейдер умножает интерполированный цвет вершины на цвет объекта.

## Лабораторная №2 — камера и освещение

В сцене два правильных октаэдра (вариант 2) и пол. Для запуска из корня проекта выполните `.\build_and_run.bat`.

- **Camera** управляет положением, поворотом и вертикальным FOV в Perspective. WASD перемещает камеру, Q/E опускает и поднимает её, перетаскивание правой кнопкой вращает. Shift ускоряет движение.
- **Lighting** содержит настройки ambient, направленного света и списки точечных источников и прожекторов с кнопками Add light и Remove light. Мягкий край пятна на полу можно проверить, изменив внешний полуугол прожектора при фиксированном внутреннем. Галочка Show light markers and cones управляет отображением цветных кубов и белых конусов.
- **Models** содержит трансформации, альбедо, цвет и показатель степени блика для каждой модели. Vertex color mix задаёт вклад цветов вершин из первой лабораторной. Анимация октаэдров запускается кнопкой Play в разделе **Animation**.

Набор `set 0` общий для сцены. В нём UBO камеры и направленного/рассеянного света (binding 0) и два SSBO с массивами точечных источников и прожекторов (bindings 1 и 2). В `set 1` у каждой модели свой UBO с матрицами и материалом. Фрагментный шейдер суммирует вклады Блинна–Фонга. Для двух локальных типов свет убывает как `1 / r²` с ограничением знаменателя рядом с источником. Отдельные шейдеры маркеров выводят их цвет напрямую.

## Лабораторная №3 — текстурирование

В сцене два правильных октаэдра (вариант 2) и пол. Для запуска из корня проекта выполните `.\build_and_run.bat`.

- **Textures** выбирает материал для каждой модели. Доступны глазурованная керамика, светящаяся печатная плата и каменная плитка.
- **Animated sampling** включает смешивание двух выборок одной albedo-текстуры и модуляцию цвета со временем. По умолчанию эффект включён на втором октаэдре. Время и флаг передаются через push constants перед отрисовкой модели.
- **Emissive only (lights off)** отключает освещение, чтобы показать светящиеся дорожки. Карта specular задаёт маску бликов. Цвет из карты emissive прибавляется после расчёта освещения по Блинну–Фонгу. Отсутствующие карты заменяет общая текстура из одного чёрного пикселя.

PNG декодируются через `stb_image`. Текстуры, вершины и индексы загружаются в память GPU через staging-буферы. У каждого материала свой набор дескрипторов с тремя текстурами. Матрицы и параметры всех моделей хранятся в одном динамическом UBO. При отрисовке модели её запись выбирается выровненным смещением в `vkCmdBindDescriptorSets`.

## Лабораторная №4 — наложение теней

Два правильных октаэдра (вариант 2) отбрасывают тени на текстурированный пол. Для запуска из корня проекта выполните `.\build_and_run.bat`. Нужен Vulkan 1.3 с поддержкой Dynamic Rendering.

- **Directional shadow** включает тень от направленного света. **Directional half extent** задаёт половину стороны области его ортографической проекции.
- **Spotlight shadow** включает тень от прожектора, выбранного в **Casting spotlight**. Положение, направление и внешний полуугол прожектора меняются в разделе **Lighting**.
- **Constant depth bias** и **Slope depth bias** регулируют смещение глубины при записи теней. **PCF radius** задаёт радиус фильтрации. При `0` выполняется одно сравнение глубины, при `1` используется сетка 3×3, при `2` — 5×5.

Перед основным проходом отдельный конвейер с вершинным шейдером `shadow.vert` записывает две карты глубины 2048×2048 через Dynamic Rendering. Для направленного света используется ортографическая проекция, для прожектора — перспективная. Основной фрагментный шейдер читает карты через `sampler2DShadow` и ослабляет прямой свет соответствующего источника.

## Getting started

You need C++ compiler, Vulkan SDK and CMake installed before you can build this project.

This project uses C++20 standard and thus requires either of those compilers:
- GCC 10.X
- Clang 10
- Microsoft Visual Studio 2019

This is officially tested on *Windows* and *GNU/Linux platforms*, no *macOS* support yet.
If you have a working macOS solution of this code, consider submitting a PR so others
can build this example code without a hassle!

<ins>**1. Downloading the repository**</ins>

Start by cloning the repository with `git clone --depth 1 https://github.com/vladeemerr/vulkan-starter-app`

This repository does not contain any submodules, it utilizes CMake's `FetchContent` feature instead.

<ins>**2. Configuring the project**</ins>

Run either one of the CMake lines to download dependencies and configure the project:

```bash
cmake --preset debug       # for GNU/Linux (GCC/Clang)
cmake --preset msvc-debug  # for Windows (Visual Studio 2019)
cmake --preset mingw-debug # for Windows (MinGW)
```

If you wish to build in `release` mode, change `debug` to `release`.

If changes are made (added/removed files), or if you want to regenerate project files, rerun the command above.

<ins>**3. Building**</ins>

To build the project, use the line below. You are most likely using `debug` preset, so
the directory that will eventually contain your build files is named `build-debug`.

Likewise for `release` that directory will be named `build-release`

Run one those commands, depending on which preset you chose:

```bash
cmake --build build-debug --parallel # for debug
cmake --build build-release --parallel # for release
```

### Running

`build-*` directory will contain the executable in one of the subdirectories after successful build.

For `msvc-{debug|release}` builds output subdirectory is set to `Debug` or `Release` respectively.
For other configurations output subdirectory is set to `vulkan-starter-app`.

**Make sure your working directory is set to the project root!**
Project root is where this README file resides. Otherwise, the
code responsible for loading shaders or other resources from files will fail,
because relative paths are used.

### Compiling shaders

`CMakeLists.txt` has a build recipe for compiling shader files
along with an application. Look for a comment in this file to see
how to compile your shaders.
