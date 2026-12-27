# Cross-library public contracts, then project checks on the complete build graph.
subdir('optics')
subdir('project')

# Only replay committed inputs. CI runs time-bounded campaigns separately.
foreach corpus, exe : fuzz_corpora
  if libfuzzer_enabled
    test(exe.name() + '_corpus', exe, args : ['-runs=0', corpus], suite : 'fuzz')
    continue
  endif

  # The standalone driver accepts one input per invocation.
  test(exe.name(), exe, suite : 'fuzz')
  paths = run_command(py, '-c', '''
from pathlib import Path
import sys
seeds = sorted(Path(sys.argv[1]).rglob("*.bin"))
if not seeds:
    sys.exit(f"No fuzz inputs in {sys.argv[1]}")
for seed in seeds:
    print(seed)
''', corpus, check : true).stdout().split('\n')
  foreach path : paths
    if path != ''
      test(exe.name() + '_' + fs.name(path), exe, args : [path], suite : 'fuzz')
    endif
  endforeach
endforeach
