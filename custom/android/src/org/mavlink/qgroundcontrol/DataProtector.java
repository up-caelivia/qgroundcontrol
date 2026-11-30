package org.mavlink.qgroundcontrol;

import android.os.Build;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyInfo;
import android.security.keystore.KeyProperties;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.security.Key;
import java.security.KeyStore;
import java.security.ProviderException;

import javax.crypto.BadPaddingException;
import javax.crypto.Cipher;
import javax.crypto.IllegalBlockSizeException;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;

public final class DataProtector {
    // Keep these values in sync with DataProtector::Result.
    private static final int SUCCESS = 0;
    private static final int INVALID_DATA = 1;
    private static final int KEY_MISSING = 2;
    private static final int BACKEND_UNAVAILABLE = 3;

    private static final String KEYSTORE = "AndroidKeyStore";
    private static final int NONCE_BYTES = 12;
    private static final int TAG_BITS = 128;

    private DataProtector() {
    }

    private static KeyStore loadKeyStore() throws GeneralSecurityException, IOException {
        KeyStore keyStore = KeyStore.getInstance(KEYSTORE);
        keyStore.load(null);
        return keyStore;
    }

    public static String keySecurityLevel(String alias) {
        try {
            Key key = loadKeyStore().getKey(alias, null);
            if (!(key instanceof SecretKey)) {
                return "unknown";
            }

            SecretKeyFactory factory = SecretKeyFactory.getInstance(key.getAlgorithm(), KEYSTORE);
            KeyInfo info = (KeyInfo) factory.getKeySpec((SecretKey) key, KeyInfo.class);

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                switch (info.getSecurityLevel()) {
                    case KeyProperties.SECURITY_LEVEL_TRUSTED_ENVIRONMENT:
                        return "TEE";
                    case KeyProperties.SECURITY_LEVEL_STRONGBOX:
                        return "StrongBox";
                    case KeyProperties.SECURITY_LEVEL_SOFTWARE:
                        return "software-backed";
                    case KeyProperties.SECURITY_LEVEL_UNKNOWN_SECURE:
                        return "hardware-backed (type unspecified)";
                    default:
                        return "unknown";
                }
            }

            return info.isInsideSecureHardware()
                    ? "hardware-backed (type unspecified)"
                    : "software-backed";
        } catch (GeneralSecurityException | IOException | ProviderException e) {
            return "unknown";
        }
    }

    public static int keyStatus(String alias) {
        try {
            KeyStore keyStore = loadKeyStore();

            if (!keyStore.containsAlias(alias)) {
                return KEY_MISSING;
            }

            Key key = keyStore.getKey(alias, null);

            if (!(key instanceof SecretKey)) {
                return BACKEND_UNAVAILABLE;
            }

            return SUCCESS;
        } catch (GeneralSecurityException | IOException | ProviderException e) {
            return BACKEND_UNAVAILABLE;
        }
    }

    public static synchronized int initializeKey(String alias) {
        try {
            KeyStore keyStore = loadKeyStore();
            if (keyStore.containsAlias(alias)) {
                return keyStore.getKey(alias, null) instanceof SecretKey
                        ? SUCCESS : BACKEND_UNAVAILABLE;
            }

            KeyGenerator generator = KeyGenerator.getInstance(
                    KeyProperties.KEY_ALGORITHM_AES, KEYSTORE);
            generator.init(new KeyGenParameterSpec.Builder(
                    alias, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                    .setKeySize(256)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setRandomizedEncryptionRequired(true)
                    .build());
            generator.generateKey();
            return SUCCESS;
        } catch (GeneralSecurityException | IOException | ProviderException e) {
            return BACKEND_UNAVAILABLE;
        }
    }

    public static int crypt(String alias, boolean encrypt, ByteBuffer source,
                            ByteBuffer context, ByteBuffer output) {
        try {
            Key key = loadKeyStore().getKey(alias, null);
            if (key == null) {
                return KEY_MISSING;
            }
            if (!(key instanceof SecretKey)) {
                return BACKEND_UNAVAILABLE;
            }

            ByteBuffer input = source.asReadOnlyBuffer();
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            if (encrypt) {
                cipher.init(Cipher.ENCRYPT_MODE, key);
                byte[] nonce = cipher.getIV();
                if (nonce == null || nonce.length != NONCE_BYTES) {
                    return BACKEND_UNAVAILABLE;
                }
                output.put(nonce);
            } else {
                if (input.remaining() <= NONCE_BYTES + TAG_BITS / 8) {
                    return INVALID_DATA;
                }
                byte[] nonce = new byte[NONCE_BYTES];
                input.get(nonce);
                cipher.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(TAG_BITS, nonce));
            }

            cipher.updateAAD(context.asReadOnlyBuffer());
            int expectedSize = output.remaining();
            return cipher.doFinal(input, output) == expectedSize ? SUCCESS : BACKEND_UNAVAILABLE;
        } catch (BadPaddingException | IllegalBlockSizeException e) {
            return encrypt ? BACKEND_UNAVAILABLE : INVALID_DATA;
        } catch (GeneralSecurityException | IOException | ProviderException e) {
            return BACKEND_UNAVAILABLE;
        }
    }
}
