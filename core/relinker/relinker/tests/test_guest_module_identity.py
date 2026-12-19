from pathlib import Path
import struct
import subprocess
import sys

from guest_import_fixtures import dynamic, executable
from test_guest_module_directories import consumer, provider
from guest_import_fixtures import fixture_directory
from test_guest_module_directories import needed_libraries


def declared_provider(value, identities, soname=None, tag=0x61000043, symbol='shared'):
    image = provider(value)
    strings = b'\0' + symbol.encode() + b'#A#B\0'
    tags = [(5, 0x2200), (10, 0), (6, 0x2280), (11, 24),
            (4, 0x2240), (7, 0x2300), (8, 0), (9, 24)]
    if soname:
        tags.append((14, len(strings)))
        strings += soname.encode() + b'\0'
    for index, identity in enumerate(identities, 1):
        tags.append((tag, (index << 48) | (0x101 << 32) | len(strings)))
        strings += identity.encode() + b'\0'
    assert len(strings) <= 0x40
    tags[1] = (10, len(strings))
    image[0x800:0x800 + len(strings)] = strings
    dynamic(image, 0x600, 176, tags)
    return image


def sce_strings(image):
    struct.pack_into('<H', image, 56, 4)
    struct.pack_into('<IIQQQQQQ', image, 232, 0x61000000, 4, 0x800, 0, 0, 0x40, 0x40, 8)
    struct.pack_into('<qQ', image, 0x600, 0x61000035, 0)
    struct.pack_into('<q', image, 0x610, 0x61000037)
    return image


def main():
    relinker = Path(sys.argv[1]).resolve()
    with fixture_directory('anyps5-module-identity-') as directory:
        work = Path(directory)

        def convert(label, request, module_name='libGuest', providers=None, guest_request=None, symbol='shared#A#B', module_directory='sce_module', extra=None, extra_dependencies=(), guest_symbol=None, guest_module_name=None):
            case = work / label
            modules = case / module_directory
            modules.mkdir(parents=True)
            (case / 'sce_module').mkdir(exist_ok=True)
            for filename, image in (providers or {'renamed.prx': declared_provider(22, ('libGuest',))}).items():
                (modules / filename).write_bytes(image)
            for filename, image in (extra or {}).items():
                target = case / filename
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(image)
            if guest_request:
                (case / 'sce_module/consumer.prx').write_bytes(consumer(
                    guest_request, symbol=symbol if guest_symbol is None else guest_symbol,
                    module_name=module_name if guest_module_name is None else guest_module_name))
            source = case / 'input.elf'
            source.write_bytes(executable(request, symbol=symbol, module_name=module_name,
                                          extra_dependencies=extra_dependencies))
            output = case / 'output.elf'
            result = subprocess.run([str(relinker), '--rpath', '$ORIGIN/custom-hosts', str(source), str(output)],
                                    capture_output=True, text=True, timeout=30)
            return result, output

        for directory in ('sce_module', 'prx'):
            result, output = convert(f'sprx-request-{directory.replace("/", "-")}',
                'libGuest.sprx', module_directory=directory, guest_request='libGuest.sprx',
                providers={'renamed.sprx': declared_provider(22, ('libGuest',))})
            assert result.returncode == 0, result.stderr
            artifact = output.parent / 'app0' / directory / 'renamed.sprx.guest.prx'
            assert artifact.is_file(), list((output.parent / 'app0').rglob('*'))
            assert len(list((output.parent / 'app0').rglob('*.guest.prx'))) == 2
            assert needed_libraries(output.read_bytes()) == [
                '$ORIGIN/app0/' + directory + '/renamed.sprx.guest.prx',
                '$ORIGIN/app0/sce_module/consumer.prx.guest.prx', 'libkernel.prx']

        for directory in ('.', 'Media/Modules'):
            for suffix in ('.prx', '.sprx', '.suprx'):
                relative = Path(directory) / ('renamed' + suffix)
                result, output = convert(f'outside-{directory.replace("/", "-")}-{suffix}',
                    'libGuest.suprx', module_directory=directory, guest_request='libGuest.suprx',
                    providers={relative.name: declared_provider(22, ('libGuest',))},
                    extra={'unused.prx': declared_provider(77, ('libUnused',)), 'opaque.sprx': b'not an ELF'})
                assert result.returncode == 0, result.stderr
                artifact = output.parent / 'app0' / (relative.as_posix() + '.guest.prx')
                assert not artifact.exists(), artifact
                assert len(list((output.parent / 'app0').rglob('*.guest.prx'))) == 1
                assert 'libGuest.prx' in needed_libraries(output.read_bytes())

        result, output = convert('outside-ambiguous', 'libGuest.suprx', module_directory='.',
            providers={'one.prx': declared_provider(22, ('libGuest',))},
            extra={'other/two.prx': declared_provider(33, ('libGuest',))})
        assert result.returncode == 0, result.stderr
        assert not list((output.parent / 'app0').rglob('*.guest.prx'))

        result, output = convert('sce-strings', 'libGuest.suprx', module_directory='sce_module',
            providers={'renamed.prx': sce_strings(declared_provider(22, ('libGuest',)))})
        assert result.returncode == 0, result.stderr

        for soname in (False, True):
            filename = 'physical.prx' if soname else 'libGuest.suprx'
            result, output = convert(f'known-before-outside-{soname}', 'libGuest.suprx',
                providers={filename: declared_provider(22, ('unrelated',), 'libGuest.suprx' if soname else None)},
                extra={'renamed.prx': declared_provider(11, ('libGuest',))})
            assert result.returncode == 0, result.stderr
            assert len(list((output.parent / 'app0').rglob('*.guest.prx'))) == 1

        malformed = declared_provider(22, ('libGuest',))
        struct.pack_into('<Q', malformed, 0x600 + 8 * 16 + 8, (1 << 48) | 0xffffffff)
        result, output = convert('direct-bad-name', 'libGuest.suprx',
            module_directory='sce_module', providers={'renamed.prx': malformed})
        assert result.returncode == 2 and 'String offset out of bounds' in result.stderr, result.stderr
        assert not output.exists()

        malformed = sce_strings(declared_provider(22, ('libGuest',)))
        struct.pack_into('<Q', malformed, 0x618, 0x100)
        result, output = convert('direct-bad-sce-range', 'libGuest.suprx',
            module_directory='sce_module', providers={'renamed.prx': malformed})
        assert result.returncode == 2 and 'SCE table exceeds dynamic data segment' in result.stderr, result.stderr
        assert not output.exists()

        unrelated = declared_provider(77, ('libUnused',))
        struct.pack_into('<qQ', unrelated, 0x600 + 5 * 16, 0x70000000, 0)
        result, output = convert('ignored-unrelated-unsupported-body', 'libGuest.suprx',
            module_directory='sce_module', extra={'unused.prx': unrelated})
        assert result.returncode == 0, result.stderr
        assert len(list((output.parent / 'app0').rglob('*.guest.prx'))) == 1

        result, output = convert('mono-versioned-dependency', 'root.prx',
            module_name='libRoot', guest_request='libmonosgen-2.0.prx', symbol='rootOnly#A#B',
            providers={
                'root.prx': declared_provider(22, ('libRoot',), symbol='rootOnly'),
                'libmonosgen-2.0.prx': declared_provider(22, ('libmonosgen',)),
                'aaa.prx': declared_provider(11, ('other',))},
            extra_dependencies=('aaa.prx',), guest_symbol='shared#A#B', guest_module_name='libmonosgen')
        assert result.returncode == 0, (result.stdout, result.stderr)
        artifact = output.parent / 'app0/sce_module/libmonosgen-2.0.prx.guest.prx'
        assert artifact.is_file(), list((output.parent / 'app0').rglob('*'))
        needed = needed_libraries(output.read_bytes())
        assert needed == ['$ORIGIN/app0/sce_module/aaa.prx.guest.prx',
                          '$ORIGIN/app0/sce_module/libmonosgen-2.0.prx.guest.prx',
                          '$ORIGIN/app0/sce_module/consumer.prx.guest.prx',
                          '$ORIGIN/app0/sce_module/root.prx.guest.prx', 'libkernel.prx'], needed
        consumer_artifact = output.parent / 'app0/sce_module/consumer.prx.guest.prx'
        assert needed_libraries(consumer_artifact.read_bytes()) == [
            '$ORIGIN/libmonosgen-2.0.prx.guest.prx', 'libkernel.prx'], needed_libraries(consumer_artifact.read_bytes())

        for tag in (0x6100000d, 0x61000043):
            for suffix in ('.suprx', '.prx', '.sprx', '.debug_prx'):
                request = 'libGuest' + suffix
                result, output = convert(f'{tag}-{suffix}', request,
                    providers={'renamed.prx': declared_provider(22, ('libGuest',), tag=tag)}, guest_request=request)
                assert result.returncode == 0, result.stderr
                needed = needed_libraries(output.read_bytes())
                assert needed == ['$ORIGIN/app0/sce_module/renamed.prx.guest.prx',
                                  '$ORIGIN/app0/sce_module/consumer.prx.guest.prx', 'libkernel.prx'], needed
                child = output.parent / 'app0/sce_module/consumer.prx.guest.prx'
                assert needed_libraries(child.read_bytes()) == ['$ORIGIN/renamed.prx.guest.prx', 'libkernel.prx']

        for suffix in ('.suprx', '.prx', '.sprx', '.debug_prx'):
            providers = {'renamed.prx': declared_provider(22, ('libGuest',)),
                         'other.prx': declared_provider(33, ('libOther',)),
                         'own.prx': declared_provider(22, ('libOwn',), symbol='own'),
                         'consumer.prx': consumer('libGuest' + suffix, module_name='libGuest')}
            result, output = convert(f'shared-{suffix}', 'libOwn.prx', module_name='libOwn',
                symbol='own#A#B', providers=providers)
            assert result.returncode == 0, result.stderr
            child = output.parent / 'app0/sce_module/consumer.prx.guest.prx'
            assert needed_libraries(child.read_bytes()) == ['$ORIGIN/renamed.prx.guest.prx', 'libkernel.prx']

        providers = {'one.prx': declared_provider(22, ('libGuest',)),
                     'two.prx': declared_provider(33, ('libGuest',), symbol='other')}
        result, output = convert('ambiguous', 'libGuest.suprx', providers=providers)
        assert result.returncode == 2 and 'Ambiguous guest module identity' in result.stderr, result.stderr
        assert not output.exists()

        for request in ('LIBGUEST.suprx', 'libGuest.xyz', 'unavailable.suprx'):
            result, output = convert(request, request, module_name=request.rsplit('.', 1)[0])
            assert result.returncode == 0, result.stderr
            assert request.replace('.suprx', '.prx') in needed_libraries(output.read_bytes())
    print('Guest module identity dependency tests passed')


if __name__ == '__main__':
    main()
