{
  "targets": [
    {
      "target_name": "liquidwindows",
      "sources": [
        "src/module.cc",
        "src/engine.cc",
        "src/follow.cc",
        "src/lens.cc",
        "src/backdrop.cc",
        "src/mag_capture.cc"
      ],
      "include_dirs": ["<!(node -p \"require('node-addon-api').include_dir\")"],
      "defines": [
        "NAPI_VERSION=8",
        "NAPI_DISABLE_CPP_EXCEPTIONS",
        "UNICODE",
        "_UNICODE",
        "NOMINMAX",
        "WIN32_LEAN_AND_MEAN"
      ],
      "libraries": [
        "d3d11.lib",
        "dxgi.lib",
        "dcomp.lib",
        "d3dcompiler.lib",
        "dwmapi.lib",
        "comctl32.lib",
        "magnification.lib",
        "user32.lib"
      ],
      "msvs_settings": {
        "VCCLCompilerTool": {
          "AdditionalOptions": ["/std:c++17", "/utf-8", "/W3"],
          "ExceptionHandling": 1
        },
        "VCLinkerTool": {
          "AdditionalOptions": ["/PDBALTPATH:%_PDB%"]
        }
      }
    }
  ]
}
