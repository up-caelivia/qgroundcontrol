package org.mavlink.qgroundcontrol;

import android.os.Build;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyInfo;
import android.security.keystore.KeyProperties;
import android.util.AtomicFile;
import android.util.Log;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.ProviderException;
import java.security.SecureRandom;
import java.security.spec.MGF1ParameterSpec;
import java.util.Arrays;

import javax.crypto.Cipher;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.OAEPParameterSpec;
import javax.crypto.spec.PSource;
import javax.crypto.spec.SecretKeySpec;

public final class RsaWrappingProbe {
    private static final String TAG = "DataProtectorProbe";
    private static final String PREFIX = "DataProtector probe: RSA ";
    private static final String KEYSTORE = "AndroidKeyStore";
    private static final String ALIAS = "org.qgroundcontrol.dataprotectorprobe.rsa-oaep-v1";
    private static final String RSA_OAEP = "RSA/ECB/OAEPPadding";
    private static final OAEPParameterSpec OAEP = new OAEPParameterSpec(
            "SHA-256", "MGF1", MGF1ParameterSpec.SHA1, PSource.PSpecified.DEFAULT);
    private static final int RSA_BITS = 2048;
    private static final int AES_BYTES = 32;
    private static final int NONCE_BYTES = 12;
    private static final int TAG_BITS = 128;
    private static final byte[] SAMPLE = "Synthetic RSA wrapping record"
            .getBytes(StandardCharsets.UTF_8);

    private RsaWrappingProbe() {
    }

    public static synchronized boolean run(String directory) {
        AtomicFile record = new AtomicFile(new File(directory, "rsa-wrapped-record-v1.bin"));
        byte[] aesKey = null;
        String operation = "opening the key store";

        try {
            KeyStore keyStore = KeyStore.getInstance(KEYSTORE);
            keyStore.load(null);

            byte[] wrapped = new byte[RSA_BITS / 8];
            byte[] nonce = new byte[NONCE_BYTES];
            byte[] ciphertext = new byte[SAMPLE.length + TAG_BITS / 8];
            boolean reopening = true;
            operation = "reading the encrypted test record";
            try (DataInputStream input = new DataInputStream(record.openRead())) {
                input.readFully(wrapped);
                input.readFully(nonce);
                input.readFully(ciphertext);
                if (input.read() != -1) {
                    throw new IOException("Unexpected record length");
                }
            } catch (FileNotFoundException e) {
                if (record.getBaseFile().exists()) {
                    throw e;
                }
                reopening = false;
            }

            if (!reopening && !keyStore.containsAlias(ALIAS)) {
                operation = "generating the RSA key";
                KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA", KEYSTORE);
                generator.initialize(new KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_DECRYPT)
                        .setKeySize(RSA_BITS)
                        .setDigests(KeyProperties.DIGEST_SHA256)
                        .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_RSA_OAEP)
                        .build());
                generator.generateKeyPair();
            }

            operation = "loading the existing RSA key";
            KeyStore.Entry entry = keyStore.getEntry(ALIAS, null);
            if (!(entry instanceof KeyStore.PrivateKeyEntry)) {
                throw new GeneralSecurityException("RSA key missing");
            }
            KeyStore.PrivateKeyEntry rsa = (KeyStore.PrivateKeyEntry) entry;
            operation = "checking RSA key protection";
            Log.i(TAG, PREFIX + "key protection: " + keyProtection(rsa.getPrivateKey()));

            if (!reopening) {
                operation = "wrapping the synthetic AES key";
                SecureRandom random = new SecureRandom();
                aesKey = new byte[AES_BYTES];
                random.nextBytes(aesKey);
                random.nextBytes(nonce);

                Cipher wrap = Cipher.getInstance(RSA_OAEP);
                wrap.init(Cipher.ENCRYPT_MODE, rsa.getCertificate().getPublicKey(), OAEP);
                wrapped = wrap.doFinal(aesKey);

                operation = "encrypting the synthetic record";
                Cipher encrypt = Cipher.getInstance("AES/GCM/NoPadding");
                encrypt.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(aesKey, "AES"),
                        new GCMParameterSpec(TAG_BITS, nonce));
                ciphertext = encrypt.doFinal(SAMPLE);
                Arrays.fill(aesKey, (byte) 0);
                aesKey = null;
            }

            operation = "unwrapping the synthetic AES key";
            Cipher unwrap = Cipher.getInstance(RSA_OAEP);
            unwrap.init(Cipher.DECRYPT_MODE, rsa.getPrivateKey(), OAEP);
            aesKey = unwrap.doFinal(wrapped);
            if (aesKey.length != AES_BYTES) {
                throw new GeneralSecurityException("Unexpected AES key length");
            }

            operation = "verifying the synthetic record";
            Cipher decrypt = Cipher.getInstance("AES/GCM/NoPadding");
            decrypt.init(Cipher.DECRYPT_MODE, new SecretKeySpec(aesKey, "AES"),
                    new GCMParameterSpec(TAG_BITS, nonce));
            if (!Arrays.equals(SAMPLE, decrypt.doFinal(ciphertext))) {
                throw new GeneralSecurityException("Synthetic record mismatch");
            }

            if (!reopening) {
                operation = "saving the wrapped key and encrypted record";
                FileOutputStream output = record.startWrite();
                try {
                    output.write(wrapped);
                    output.write(nonce);
                    output.write(ciphertext);
                    record.finishWrite(output);
                } catch (IOException e) {
                    record.failWrite(output);
                    throw e;
                }
            }

            Log.i(TAG, PREFIX + (reopening
                    ? "reopened persisted record with the wrapped AES key"
                    : "saved wrapped AES key and encrypted record"));
            return true;
        } catch (GeneralSecurityException | IOException | ProviderException e) {
            Log.e(TAG, PREFIX + "failed while " + operation + " (" + e.getClass().getSimpleName() + ")");
            return false;
        } finally {
            if (aesKey != null) {
                Arrays.fill(aesKey, (byte) 0);
            }
        }
    }

    private static String keyProtection(PrivateKey key) throws GeneralSecurityException {
        KeyInfo info = KeyFactory.getInstance(key.getAlgorithm(), KEYSTORE)
                .getKeySpec(key, KeyInfo.class);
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
    }
}
