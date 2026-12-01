# Shader integration checks

This CMake project builds the pinned Vita3K shader translator with the repository's build-local translation patches and runs focused checks against real `.gxp` fixtures. It covers shader layout, captured vertex input declarations, framebuffer reads and framebuffer gamma translation. These are translation checks; rendered correctness and Switch behavior require separate validation.

Configure from this directory with CMake and Ninja, with the repository submodules initialized. The `framebuffer_gamma_translation` test creates a temporary derivative of `clear_f.gxp` and checks generated GLSL with the framebuffer-read option both disabled and enabled. It does not modify the source fixture.
