use ring::rand::SystemRandom;
use ring::signature::{Ed25519KeyPair, KeyPair};
use std::fs::File;
use std::io::{self, Read, Write};
use std::path::Path;
use tempfile::NamedTempFile;

fn read_key(file: File) -> io::Result<Ed25519KeyPair> {
    let mut bytes = Vec::new();
    file.take(256).read_to_end(&mut bytes)?;
    Ed25519KeyPair::from_pkcs8(&bytes).map_err(|_| io::Error::other("invalid installation key"))
}

fn load(path: &Path) -> io::Result<Ed25519KeyPair> {
    match File::open(path) {
        Ok(file) => return read_key(file),
        Err(e) if e.kind() == io::ErrorKind::NotFound => (),
        Err(e) => return Err(e),
    }

    let key = Ed25519KeyPair::generate_pkcs8(&SystemRandom::new())
        .map_err(|_| io::Error::other("key generation failed"))?;
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    // Write into a private temporary file first and publish without replacing
    // an existing identity. Concurrent clients then use the winning key.
    let mut file = NamedTempFile::new_in(parent)?;
    file.write_all(key.as_ref())?;
    file.as_file().sync_all()?;
    match file.persist_noclobber(path) {
        Ok(_) => Ed25519KeyPair::from_pkcs8(key.as_ref())
            .map_err(|_| io::Error::other("invalid installation key")),
        Err(e) if e.error.kind() == io::ErrorKind::AlreadyExists => read_key(File::open(path)?),
        Err(e) => Err(e.error),
    }
}

#[allow(non_snake_case)]
pub(crate) fn RustSignIndicatorInstallation(path: &[u8], answer: &mut [u8]) -> bool {
    if answer.len() != 160 || path.is_empty() {
        return false;
    }
    let Ok(path) = std::str::from_utf8(path) else {
        return false;
    };
    let Ok(key) = load(Path::new(path)) else {
        return false;
    };
    answer[64..96].copy_from_slice(key.public_key().as_ref());
    let mut message = b"BestClient/indicator/install/v1".to_vec();
    message.extend_from_slice(&answer[..96]);
    answer[96..].copy_from_slice(key.sign(&message).as_ref());
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use ring::signature::{UnparsedPublicKey, ED25519};

    #[test]
    fn signs_with_same_key_after_reload() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("installation.key");
        let name = path
            .to_str()
            .ok_or_else(|| io::Error::other("non-UTF-8 test path"))?
            .as_bytes();
        let mut a = [1; 160];
        let mut b = [2; 160];
        assert!(RustSignIndicatorInstallation(name, &mut a));
        assert!(RustSignIndicatorInstallation(name, &mut b));
        assert_eq!(a[64..96], b[64..96]);
        assert_ne!(a[96..], b[96..]);
        let key = UnparsedPublicKey::new(&ED25519, &a[64..96]);
        let mut message = b"BestClient/indicator/install/v1".to_vec();
        message.extend_from_slice(&a[..96]);
        assert!(key.verify(&message, &a[96..]).is_ok());
        assert!(key.verify(&message, &b[96..]).is_err());
        assert!(!RustSignIndicatorInstallation(name, &mut b[..64]));
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(std::fs::metadata(&path)?.permissions().mode() & 0o077, 0);
        }
        Ok(())
    }

    #[test]
    fn concurrent_creation_uses_one_key() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("installation.key");
        let barrier = std::sync::Barrier::new(8);
        std::thread::scope(|scope| -> io::Result<()> {
            let workers: Vec<_> = (0..8)
                .map(|_| {
                    scope.spawn(|| {
                        barrier.wait();
                        load(&path).map(|key| key.public_key().as_ref().to_vec())
                    })
                })
                .collect();
            let keys: Vec<_> = workers
                .into_iter()
                .map(|worker| {
                    worker
                        .join()
                        .map_err(|_| io::Error::other("key worker panicked"))?
                })
                .collect::<io::Result<_>>()?;
            let expected = load(&path)?;
            for key in keys {
                assert_eq!(key, expected.public_key().as_ref());
            }
            Ok(())
        })?;
        assert_eq!(std::fs::read_dir(dir.path())?.count(), 1);
        Ok(())
    }

    #[test]
    fn invalid_existing_key_is_not_replaced() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("installation.key");
        std::fs::write(&path, b"incomplete")?;
        assert!(load(&path).is_err());
        assert_eq!(std::fs::read(&path)?, b"incomplete");
        Ok(())
    }

    #[test]
    fn incomplete_temporary_file_does_not_block_creation() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let mut incomplete = NamedTempFile::new_in(dir.path())?;
        incomplete.write_all(b"incomplete")?;
        let path = dir.path().join("installation.key");
        let key = load(&path)?;
        assert_eq!(
            key.public_key().as_ref(),
            load(&path)?.public_key().as_ref()
        );
        assert_eq!(std::fs::read(incomplete.path())?, b"incomplete");
        Ok(())
    }
}
