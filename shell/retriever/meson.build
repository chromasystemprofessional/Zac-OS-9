# Retriever: folder pairs kept alike with rsync (retriever/sync.cpp).
executable('zacos9-retriever',
  'main.cpp', 'sync.cpp',
  link_with: panelkit,
  include_directories: include_directories('../finder', '../panels'),
  dependencies: [shell_common_dep, platinum_dep, qt6, wayland_client],
  install: true,
)
test('retriever-sync',
  executable('test-retriever-sync', '../../tests/retriever/test_sync.cpp', 'sync.cpp',
    dependencies: [shell_common_dep, qt6],
    build_by_default: false,
  ),
  timeout: 30,
)
