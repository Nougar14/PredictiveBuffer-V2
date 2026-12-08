# Predictive Input Buffer v2.0.1 (GD 2.209 / Geode 6.1.0)

Reescritura del mod para Geometry Dash 2.209 (2.2091) y Geode v6.
Funciona con TODOS los vehículos y la ventana del buffer es configurable de 1 a 16 frames.

## Como obtener el archivo .geode (sin instalar nada en tu PC)

1. Crea una cuenta gratis en https://github.com y crea un repositorio nuevo (puede ser privado).
2. Sube TODO el contenido de esta carpeta al repositorio (arrastrando los archivos en "Add file > Upload files").
   Importante: que se suba tambien la carpeta oculta `.github` (con `workflows/build.yml`).
   Si no la ves, crea el archivo a mano: "Add file > Create new file" con el nombre `.github/workflows/build.yml` y pega su contenido.
3. Ve a la pestana **Actions**, entra en "Build Geode mod" y pulsa **Run workflow**.
4. Cuando termine (unos 5-10 min), abre la ejecucion y descarga el artefacto **PredictiveBuffer**: dentro esta `ai.predictivebuffer.geode`.
5. Copia ese `.geode` a la carpeta `geode/mods` de tu Geometry Dash (o arrastralo sobre el juego).

## Requisitos
- Geometry Dash 2.209 en Steam (Windows).
- Geode 6.1.0 (la v5 NO sirve para 2.209):
  https://github.com/geode-sdk/geode/releases/tag/v6.1.0

## Si falla la compilacion
Copia el error del log de Actions y mandamelo; lo corrijo.
