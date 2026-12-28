use ring::rand::SystemRandom;
use ring::signature::{Ed25519KeyPair, KeyPair};
use std::fs::{File, OpenOptions};
use std::io::{self, Read, Write};
use std::path::Path;

fn load(path: &Path) -> io::Result<Ed25519KeyPair> {
    let mut options = OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    let mut bytes = Vec::new();
    match File::open(path) {
        Ok(file) => {
            file.take(256).read_to_end(&mut bytes)?;
        }
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            let key = Ed25519KeyPair::generate_pkcs8(&SystemRandom::new())
                .map_err(|_| io::Error::other("key generation failed"))?;
            let mut file = options.open(path)?;
            file.write_all(key.as_ref())?;
            file.sync_all()?;
            bytes.extend_from_slice(key.as_ref());
        }
        Err(e) => return Err(e),
    }
    Ed25519KeyPair::from_pkcs8(&bytes).map_err(|_| io::Error::other("invalid installation key"))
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
    fn signs_with_same_key_after_reload() {
        let path = std::env::temp_dir().join(format!("bc-install-{}.test", std::process::id()));
        assert!(!path.exists());
        let name = path.to_str().unwrap().as_bytes();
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
        std::fs::remove_file(path).unwrap();
    }
}
