# StreamPulse Android (C++20 + Dear ImGui + OpenGL ES 3 + miniaudio)

Application Android de StreamPulse conservant la même architecture C++20 que la version desktop (`src/`), adaptée pour téléphone.

## Structure (`android/app/src/main/cpp/`)
- `main.cpp` : Point d'entrée `android_main` (`android_native_app_glue`, EGL + OpenGL ES 3.0, `imgui_impl_android`, `imgui_impl_opengl3`, pont JNI).
- `library/Models.hpp` & `LibraryManager.cpp` : Modèles (`Track`, `Playlist`, `AppSettings`, `SleepTimerSettings`) et sauvegarde JSON (`library.json`). **Stats supprimées.**
- `media/MediaPlayer.cpp` : Moteur audio `miniaudio` (AAudio / OpenSL ES) avec EQ 5 bandes, Préampli, Balance, Largeur Stéréo, Mode Mono, Limiteur Doux et Fondu Sleep Timer.
- `render/GLTexture.cpp` : Textures OpenGL ES 3.0 (équivalent `VulkanTexture`).
- `ui/IconStore.cpp`, `ui/Templates.cpp`, `ui/AppUI.cpp` :
  - **GUI Téléphone** basée sur le mode mobile de `src/ui/AppUI.cpp` (barre du haut, navigation en bas à 5 onglets, mini-lecteur, lecteur Focus plein écran avec animation cubique `1 - (1 - t)^3` et file d'attente glissante).
  - **Sleep Timer (Pause Automatique)** avec 2 options activables/désactivables indépendamment :
    1. **Arrêt après une durée** (minuteur en minutes + raccourcis `15m`, `30m`, `45m`, `60m`, `120m`).
    2. **Arrêt à une heure précise** (`HH:MM` 24h).
    3. **Fondu audio (3s)** optionnel avant la pause.

## Compilation
Ouvrir le dossier `android/` dans **Android Studio** (avec NDK r25+ et CMake 3.22.1+ installés via SDK Manager), puis lancer **Build > Make Project** ou **Run**.
