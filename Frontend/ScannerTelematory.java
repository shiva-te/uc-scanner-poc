import javax.imageio.ImageIO;
import javax.swing.Timer;
import javax.swing.*;
import javax.swing.border.EmptyBorder;
import javax.swing.border.TitledBorder;
import java.awt.*;
import java.awt.event.ActionEvent;
import java.awt.event.ActionListener;
import java.awt.image.BufferedImage;
import java.io.*;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.List;
import java.util.*;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class ScannerTelematory extends JFrame {

    public static final String SUCCESS = "SUCCESS";
    public static final String FAILED = "FAILED";
    public static final String REQUEST_ID = "X-Request-ID";
    private static final String PIPE_NAME = "\\\\.\\pipe\\ScannerPipe";
    private static final int HEADER_SIZE = 4;
    // Left panel components
    private final JList<String> scannerList = new JList<>();
    private final JButton refreshBtn = new JButton("Refresh");
    private final JButton scanBtn = new JButton("Scan");

    // Right panel components
    private final JLabel imageLabel = new JLabel();
    private final JButton zoomInBtn = new JButton("Zoom In");
    private final JButton zoomOutBtn = new JButton("Zoom Out");
    private final JButton prevBtn = new JButton("Prev");
    private final JButton nextBtn = new JButton("Next");
    private final JButton scanNextBtn = new JButton("Scan Next");
    private final JButton cancelBtn = new JButton("Cancel");
    private final JButton saveBtn = new JButton("Done");
    private final JLabel pageLabel = new JLabel("Page 0/0", SwingConstants.CENTER);

    // Status UI
    private final JTextArea statusArea = new JTextArea(8, 40);
    private final JProgressBar progressBar = new JProgressBar(0, 100);

    // Data & Communication
    private final List<BufferedImage> scannedPages = new ArrayList<>();
    private final ExecutorService executor = Executors.newCachedThreadPool();
    private int currentPageIndex = -1;
    private FileChannel pipeChannel;
    private RandomAccessFile pipeFile;
    private BufferedImage currentImage;
    private double currentScale = 1.0;
    private boolean isScanning = false;
    private Timer progressTimer;
    private JComboBox<String> dpiCombo;

    // Operator ID (entered at startup)
    private String stationId;
    private String enrollmentAgency;
    private String registrar;
    private String operatorID = "";

    private long totalScanTime = 0;
    private int numberOfPagesScanned = 0;
    private boolean scanFailed = false;


    public ScannerTelematory() {
        setupUI();
        askOperatorAndStationDetails();
        setupActions();
        updateControls();
        connectToPipe();
    }

    public static void main(String[] args) {
        SwingUtilities.invokeLater(() -> {
            try {
                UIManager.setLookAndFeel(UIManager.getSystemLookAndFeelClassName());
                new ScannerTelematory().setVisible(true);
            } catch (Exception e) {
                e.printStackTrace();
            }
        });
    }

// ------------------ UI Setup Methods ------------------

    private void setupUI() {
        setTitle("UIDAI Scanner Client");
        setDefaultCloseOperation(JFrame.EXIT_ON_CLOSE);
        setSize(1200, 800);
        setLocationRelativeTo(null);

        // UIDAI Color Scheme
        Color primaryBlue = new Color(0, 51, 102);
        Color backgroundGray = new Color(240, 240, 240);

        // Main Container with Header
        JPanel mainPanel = new JPanel(new BorderLayout());
        mainPanel.setBackground(backgroundGray);

        // Header Panel
        JPanel headerPanel = new JPanel();
        headerPanel.setLayout(new BoxLayout(headerPanel, BoxLayout.Y_AXIS));
        headerPanel.setBackground(primaryBlue);
        headerPanel.setPreferredSize(new Dimension(getWidth(), 60));
        headerPanel.add(Box.createVerticalGlue());

        JLabel headerLabel = new JLabel("UIDAI Document Scanning System");
        headerLabel.setForeground(Color.WHITE);
        headerLabel.setFont(new Font("Arial", Font.BOLD, 24));
        headerLabel.setAlignmentX(Component.CENTER_ALIGNMENT);
        headerPanel.add(headerLabel);
        headerPanel.add(Box.createVerticalGlue());
        mainPanel.add(headerPanel, BorderLayout.NORTH);

// Content panel with left and right.
        JPanel content = new JPanel(new GridBagLayout());
        content.setBorder(new EmptyBorder(20, 20, 20, 20));
        GridBagConstraints gbc = new GridBagConstraints();

// Left panel: Scanner list + Refresh and Scan.
        gbc.gridx = 0;
        gbc.gridy = 0;
        gbc.weightx = 0.3;
        gbc.weighty = 1;
        gbc.fill = GridBagConstraints.BOTH;
        gbc.insets = new Insets(0, 0, 0, 20);
        content.add(createScannerPanel(), gbc);

// Right panel: Image preview and control rows.
        gbc.gridx = 1;
        gbc.weightx = 0.7;
        gbc.insets = new Insets(0, 0, 0, 0);
        content.add(createImagePanel(), gbc);

        mainPanel.add(content, BorderLayout.CENTER);
        mainPanel.add(createStatusBar(), BorderLayout.SOUTH);
        add(mainPanel);
    }

    // Left panel creation.
    private JPanel createScannerPanel() {
        JPanel panel = new JPanel(new BorderLayout());
        panel.setBorder(new TitledBorder("Scanners"));
        scannerList.setFont(new Font("Arial", Font.PLAIN, 14));
        JScrollPane listScroll = new JScrollPane(scannerList);
        listScroll.setPreferredSize(new Dimension(300, 400));

        // Create DPI selection panel
        JPanel dpiPanel = new JPanel(new FlowLayout(FlowLayout.LEFT, 5, 5));
        JLabel dpiLabel = new JLabel("Select Resolution:");
        dpiLabel.setFont(new Font("Arial", Font.BOLD, 24));
        dpiLabel.setForeground(new Color(2, 1, 1));
        dpiPanel.add(dpiLabel);
        String[] dpiOptions = {"150", "200", "250", "300", "350", "400"};
        dpiCombo = new JComboBox<>(dpiOptions);
        dpiCombo.setSelectedItem("300");  // default DPI
        dpiCombo.setFont(new Font("Arial", Font.BOLD, 18));
        dpiPanel.add(dpiCombo);

        JPanel btnPanel = new JPanel(new GridLayout(1, 2, 5, 5));
        styleButton(refreshBtn, new Color(94, 170, 232));
        styleButton(scanBtn, new Color(34, 139, 34));
        btnPanel.add(refreshBtn);
        btnPanel.add(scanBtn);

        // Combine scanner list and DPI panel in a vertical box
        JPanel leftPanel = new JPanel(new BorderLayout());
        leftPanel.add(listScroll, BorderLayout.CENTER);
        leftPanel.add(dpiPanel, BorderLayout.SOUTH);

        panel.add(leftPanel, BorderLayout.CENTER);
        panel.add(btnPanel, BorderLayout.SOUTH);
        return panel;
    }

    // Right panel creation.
    private JPanel createImagePanel() {
        JPanel panel = new JPanel(new BorderLayout());
        panel.setBorder(new TitledBorder("Preview"));
        imageLabel.setHorizontalAlignment(JLabel.CENTER);
        imageLabel.setVerticalAlignment(JLabel.CENTER);
        imageLabel.setOpaque(true);
        imageLabel.setBackground(Color.WHITE);
        JScrollPane scroll = new JScrollPane(imageLabel);
        panel.add(scroll, BorderLayout.CENTER);

// Control container with two rows.
        JPanel controlsContainer = new JPanel();
        controlsContainer.setLayout(new BoxLayout(controlsContainer, BoxLayout.Y_AXIS));
        controlsContainer.setBackground(new Color(220, 220, 220));

// Top row: control buttons.
        JPanel controlsRow = new JPanel(new FlowLayout(FlowLayout.CENTER, 5, 2));
        controlsRow.setBackground(new Color(220, 220, 220));
        controlsRow.setPreferredSize(new Dimension(600, 30));

        styleSmallButton(zoomOutBtn);
        styleSmallButton(zoomInBtn);
        styleSmallButton(prevBtn);
        styleSmallButton(nextBtn);
        styleSmallButton(scanNextBtn);
        styleSmallButton(cancelBtn);
        styleSmallButton(saveBtn);

        zoomInBtn.setForeground(Color.BLACK);
        zoomOutBtn.setForeground(Color.BLACK);
        prevBtn.setForeground(Color.BLACK);
        nextBtn.setForeground(Color.BLACK);
        scanNextBtn.setForeground(Color.BLACK);
        cancelBtn.setForeground(Color.BLACK);
        saveBtn.setForeground(Color.BLACK);

        controlsRow.add(zoomOutBtn);
        controlsRow.add(zoomInBtn);
        controlsRow.add(prevBtn);
        controlsRow.add(nextBtn);
        controlsRow.add(scanNextBtn);
        controlsRow.add(cancelBtn);
        controlsRow.add(saveBtn);

// Bottom row: page status.
        JPanel statusRow = new JPanel(new FlowLayout(FlowLayout.CENTER, 5, 0));
        statusRow.setBackground(Color.WHITE);
        statusRow.setPreferredSize(new Dimension(600, 20));
        pageLabel.setFont(new Font("Arial", Font.PLAIN, 12));
        pageLabel.setForeground(Color.BLACK);
        pageLabel.setBorder(new EmptyBorder(4, 0, 0, 0));
        pageLabel.setOpaque(true);
        pageLabel.setBackground(Color.WHITE);
        statusRow.add(pageLabel);

        controlsContainer.add(controlsRow);
        controlsContainer.add(statusRow);
        panel.add(controlsContainer, BorderLayout.SOUTH);

// Zoom actions.
        zoomInBtn.addActionListener(e -> zoomImage(currentScale * 1.1));
        zoomOutBtn.addActionListener(e -> zoomImage(currentScale / 1.1));

        return panel;
    }

    // Status bar creation.
    private JPanel createStatusBar() {
        JPanel panel = new JPanel(new BorderLayout());
        statusArea.setEditable(false);
        statusArea.setFont(new Font("Arial", Font.PLAIN, 12));
        panel.add(new JScrollPane(statusArea), BorderLayout.CENTER);
        progressBar.setStringPainted(true);
        progressBar.setForeground(new Color(57, 199, 57));
        panel.add(progressBar, BorderLayout.EAST);
        return panel;
    }

    // Standard button style.
    private void styleButton(JButton btn, Color bg) {
        btn.setBackground(bg);
        btn.setForeground(Color.BLACK);
        btn.setFont(new Font("Arial", Font.BOLD, 14));
        btn.setFocusPainted(false);
        btn.setBorder(new EmptyBorder(8, 15, 8, 15));
    }

    // Small button style for control row.
    private void styleSmallButton(JButton btn) {
        btn.setBackground(new Color(70, 130, 180)); // Steel blue
        btn.setForeground(Color.BLACK);
        btn.setFont(new Font("Arial", Font.BOLD, 12));
        btn.setBorder(new EmptyBorder(5, 10, 5, 10));
        btn.setFocusPainted(false);
        btn.setPreferredSize(new Dimension(80, 25));
        if (btn == scanNextBtn) {
            btn.setBackground(new Color(34, 139, 34)); // Forest green
        } else if (btn == saveBtn) {
            btn.setBackground(new Color(178, 34, 34)); // Firebrick
        }
    }

    // ------------------ Action Setup Methods ------------------
    private boolean checkOnlineStatus() {
        final JDialog dialog = new JDialog(this, "Checking Internet Connection", true);
        JPanel panel = new JPanel(new BorderLayout(10, 10));
        panel.setBorder(new EmptyBorder(10, 10, 10, 10));

        JLabel messageLabel = new JLabel("Checking your internet connection...");
        messageLabel.setFont(new Font("Arial", Font.PLAIN, 14));
        panel.add(messageLabel, BorderLayout.NORTH);

        JProgressBar progressBar = new JProgressBar();
        progressBar.setIndeterminate(true);
// Set the progress bar to a light green color
        progressBar.setForeground(new Color(144, 238, 144)); // Light green
        panel.add(progressBar, BorderLayout.CENTER);

        dialog.getContentPane().add(panel);
        dialog.setSize(350, 120);
        dialog.setLocationRelativeTo(this);

// Use a SwingWorker to perform the connectivity check in the background.
        final boolean[] connectionSuccessful = new boolean[1];
        SwingWorker<Boolean, Void> worker = new SwingWorker<Boolean, Void>() {
            @Override
            protected Boolean doInBackground() {
                try {
                    System.out.println("checking internet connection");
// Use a HEAD request to avoid downloading content
                    URL url = new URL("https://tathya.uidai.gov.in");
                    HttpURLConnection connection = (HttpURLConnection) url.openConnection();
                    System.out.println("checking internet connection");
                    connection.setRequestMethod("HEAD");
                    connection.setConnectTimeout(5000);
                    connection.setReadTimeout(50000);
                    System.out.println("checking internet connection");
                    int responseCode = connection.getResponseCode();
                    System.out.println("checking internet connection");

                    System.out.println("checking internet connection   " + responseCode);
// Consider any response code from 200 to 399 as successful
                    return (200 <= responseCode && responseCode < 400);
                } catch (Exception ex) {
                    System.out.println(ex.getMessage());
                    logStatus(ex.getMessage());
                    return true;
                }
            }

            @Override
            protected void done() {
                try {
                    connectionSuccessful[0] = get();
                } catch (Exception ex) {
                    connectionSuccessful[0] = false;
                }
                dialog.dispose();
            }
        };

        worker.execute();
        dialog.setVisible(true); // This call blocks until the dialog is disposed.
        return connectionSuccessful[0];
    }

    private void setupActions() {
        refreshBtn.addActionListener(e -> refreshScanners());
        scanBtn.addActionListener(e -> startScan());
        scanNextBtn.addActionListener(e -> startScan());
        prevBtn.addActionListener(e -> showPrevious());
        nextBtn.addActionListener(e -> showNext());
        saveBtn.addActionListener(e -> completeScan());
        cancelBtn.addActionListener(e -> cancelScan());
    }

    // Show a non-cancellable dialog to obtain the operator ID.
    private void askOperatorAndStationDetails() {
        if (!checkOnlineStatus()) {
            JOptionPane.showMessageDialog(this, "Unable to reach client.uidai.gov.in.\nPlease check your network connection.", "Network Error", JOptionPane.ERROR_MESSAGE);
            System.exit(1);
        }
        while (true) {
            JPanel panel = new JPanel(new GridBagLayout());
            panel.setBackground(new Color(240, 240, 240));
            GridBagConstraints gbc = new GridBagConstraints();
            gbc.insets = new Insets(5, 5, 5, 5);
            gbc.anchor = GridBagConstraints.WEST;
            gbc.gridx = 0;
            gbc.gridy = 0;

            JLabel statusLabel = new JLabel("Status: Online");
            statusLabel.setFont(new Font("Arial", Font.BOLD, 14));
            statusLabel.setForeground(new Color(0, 51, 102));
            panel.add(statusLabel, gbc);

            // Station ID (digits only, exactly 5 characters)
            gbc.gridy++;
            gbc.gridx = 0;
            JLabel stationLabel = new JLabel("Station ID (5 digits):");
            stationLabel.setFont(new Font("Arial", Font.PLAIN, 12));
            panel.add(stationLabel, gbc);
            gbc.gridx = 1;
            JTextField stationField = new JTextField("Enter exactly 5 digits");
            stationField.setForeground(Color.GRAY);
            stationField.addFocusListener(new java.awt.event.FocusAdapter() {
                @Override
                public void focusGained(java.awt.event.FocusEvent e) {
                    if (stationField.getText().equals("Enter exactly 5 digits")) {
                        stationField.setText("");
                        stationField.setForeground(Color.BLACK);
                    }
                }

                @Override
                public void focusLost(java.awt.event.FocusEvent e) {
                    if (stationField.getText().isEmpty()) {
                        stationField.setText("Enter exactly 5 digits");
                        stationField.setForeground(Color.GRAY);
                    }
                }
            });
            panel.add(stationField, gbc);

            // Enrollment Agency (digits only, exactly 4 characters)
            gbc.gridx = 0;
            gbc.gridy++;
            JLabel agencyLabel = new JLabel("Enrollment Agency (4 digits):");
            agencyLabel.setFont(new Font("Arial", Font.PLAIN, 12));
            panel.add(agencyLabel, gbc);
            gbc.gridx = 1;
            JTextField agencyField = new JTextField("Enter exactly 4 digits");
            agencyField.setForeground(Color.GRAY);
            agencyField.addFocusListener(new java.awt.event.FocusAdapter() {
                @Override
                public void focusGained(java.awt.event.FocusEvent e) {
                    if (agencyField.getText().equals("Enter exactly 4 digits")) {
                        agencyField.setText("");
                        agencyField.setForeground(Color.BLACK);
                    }
                }

                @Override
                public void focusLost(java.awt.event.FocusEvent e) {
                    if (agencyField.getText().isEmpty()) {
                        agencyField.setText("Enter exactly 4 digits");
                        agencyField.setForeground(Color.GRAY);
                    }
                }
            });
            panel.add(agencyField, gbc);

            // Registrar (digits only, exactly 3 characters)
            gbc.gridx = 0;
            gbc.gridy++;
            JLabel registrarLabel = new JLabel("Registrar (3 digits):");
            registrarLabel.setFont(new Font("Arial", Font.PLAIN, 12));
            panel.add(registrarLabel, gbc);
            gbc.gridx = 1;
            JTextField registrarField = new JTextField("Enter exactly 3 digits");
            registrarField.setForeground(Color.GRAY);
            registrarField.addFocusListener(new java.awt.event.FocusAdapter() {
                @Override
                public void focusGained(java.awt.event.FocusEvent e) {
                    if (registrarField.getText().equals("Enter exactly 3 digits")) {
                        registrarField.setText("");
                        registrarField.setForeground(Color.BLACK);
                    }
                }

                @Override
                public void focusLost(java.awt.event.FocusEvent e) {
                    if (registrarField.getText().isEmpty()) {
                        registrarField.setText("Enter exactly 3 digits");
                        registrarField.setForeground(Color.GRAY);
                    }
                }
            });
            panel.add(registrarField, gbc);

            // Operator ID (optional)
            gbc.gridx = 0;
            gbc.gridy++;
            JLabel operatorLabel = new JLabel("Operator ID (optional):");
            operatorLabel.setFont(new Font("Arial", Font.PLAIN, 12));
            panel.add(operatorLabel, gbc);
            gbc.gridx = 1;
            JTextField operatorField = new JTextField("Optional operator ID");
            operatorField.setForeground(Color.GRAY);
            operatorField.addFocusListener(new java.awt.event.FocusAdapter() {
                @Override
                public void focusGained(java.awt.event.FocusEvent e) {
                    if (operatorField.getText().equals("Optional operator ID")) {
                        operatorField.setText("");
                        operatorField.setForeground(Color.BLACK);
                    }
                }

                @Override
                public void focusLost(java.awt.event.FocusEvent e) {
                    if (operatorField.getText().isEmpty()) {
                        operatorField.setText("Optional operator ID");
                        operatorField.setForeground(Color.GRAY);
                    }
                }
            });
            panel.add(operatorField, gbc);

            int result = JOptionPane.showConfirmDialog(this, panel, "Enter Station & Registration Details", JOptionPane.OK_CANCEL_OPTION, JOptionPane.PLAIN_MESSAGE);
            if (result == JOptionPane.OK_OPTION) {
                String st = stationField.getText().trim();
                String ag = agencyField.getText().trim();
                String reg = registrarField.getText().trim();
                String op = operatorField.getText().trim();

                // If the fields still contain placeholders, treat them as empty.
                if (st.equals("Enter exactly 5 digits")) st = "";
                if (ag.equals("Enter exactly 4 digits")) ag = "";
                if (reg.equals("Enter exactly 3 digits")) reg = "";

                // Validate that stationId, enrollmentAgency, and registrar contain only digits and are of required lengths.
                if (!st.matches("\\d{5}") || !ag.matches("\\d{4}") || !reg.matches("\\d{3}")) {
                    JOptionPane.showMessageDialog(this, "Please enter valid values:\n• Station ID must be 5 digits\n• Enrollment Agency must be 4 digits\n• Registrar must be 3 digits", "Invalid Input", JOptionPane.ERROR_MESSAGE);
                    continue; // re-show the popup if validation fails
                }
                stationId = st;
                enrollmentAgency = ag;
                registrar = reg;
                operatorID = op.equals("Optional operator ID") ? "" : op; // treat placeholder as empty
                logStatus("Details set - Station ID: " + stationId + ", Enrollment Agency: " + enrollmentAgency + ", Registrar: " + registrar + ", Operator ID: " + operatorID);
                break;
            } else {
                System.exit(1);
            }
        }
    }

    // "Complete Scan" clears the scanned data after saving.
    private void completeScan() {
        if (numberOfPagesScanned > 0) {
            sendScanMetrics(SUCCESS, totalScanTime / numberOfPagesScanned, numberOfPagesScanned, null);
        }
        numberOfPagesScanned = 0;
        totalScanTime = 0;
        isScanning = false;
        scanBtn.setEnabled(true);
        scanNextBtn.setEnabled(true);
        scannedPages.clear();
        currentPageIndex = -1;
        currentImage = null;
        imageLabel.setIcon(null);
        pageLabel.setText("Page 0/0");
        logStatus("Scan completed; data cleared");
        updateControls();
    }

    private void connectToPipe() {
        executor.execute(() -> {
            try {
                pipeFile = new RandomAccessFile(PIPE_NAME, "rw");
                pipeChannel = pipeFile.getChannel();
                logStatus("Connected to scanner service");
                refreshScanners();
            } catch (Exception e) {
                logStatus("Connection error: " + e.getMessage());
            }
        });
    }

    private void refreshScanners() {
        sendCommand("LIST", response -> SwingUtilities.invokeLater(() -> {
            String[] listScannersResponse = response.split(":", 2);

            if (response.startsWith("LIST SUCCESS:")) {
                scannerList.setListData(listScannersResponse[1].split("\n"));
                logStatus("Scanners refreshed");
            } else {
                scannerList.removeAll();
                logStatus("Failed to refresh the scanners");
            }
        }));
    }

    // Start scan: sends "SCAN:<scannerName>"
    private void startScan() {
        String scanner = scannerList.getSelectedValue();
        if (scanner == null || scanner.trim().isEmpty()) {
            logStatus("Please select a scanner");
            return;
        }

        String selectedDpi = (String) dpiCombo.getSelectedItem();
        if (selectedDpi == null || selectedDpi.isEmpty()) selectedDpi = "300";
        isScanning = true;
        scanBtn.setEnabled(false);
        scanNextBtn.setEnabled(false);
        progressBar.setValue(0);
        startProgressTimer();
        String command = "SCAN:" + scanner + ":dpi=" + selectedDpi;
        long scanStartTime = System.currentTimeMillis();
        String finalSelectedDpi = selectedDpi;
        sendCommand(command, response -> {
            stopProgressTimer();
            if (response.startsWith("SCAN SUCCESS:")) {
                isScanning = false;
// Process the image data from scan.
                processScanResult(response.split(":", 2)[1].trim());
                dpiCombo.setEnabled(false);
                long timeForCurrentPage = System.currentTimeMillis() - scanStartTime;
// Report a successful scan to the backend.
                totalScanTime += (timeForCurrentPage);

                logStatus("time take for DPI " + finalSelectedDpi + " is : " + timeForCurrentPage);
                numberOfPagesScanned++;
            } else {
                logStatus("Scan failed");
                isScanning = false;
                SwingUtilities.invokeLater(() -> {
                    if (scannedPages.isEmpty()) {
                        scanBtn.setEnabled(true);
                        dpiCombo.setEnabled(true);
                    } else {
                        scanNextBtn.setEnabled(true);
                    }
                });
                scanFailed = true;
// Report a failed scan to the backend.
                String crashLogs = extractCrashLogs(response);
                sendScanMetrics(FAILED, 1000000, 0, crashLogs);
                numberOfPagesScanned = 0;
                totalScanTime = 0;
            }
        });
    }

    private String extractCrashLogs(String response) {
        if (response.contains("{\"timestamp\":")) {
            return response.substring(response.indexOf("{\"timestamp\":"));
        }
        return "No detailed logs available.";
    }

    // Timer to simulate progress.
    private void startProgressTimer() {
        progressTimer = new Timer(100, new ActionListener() {
            @Override
            public void actionPerformed(ActionEvent e) {
                int val = progressBar.getValue();
                if (val < 90) {
                    progressBar.setValue(val + 1);
                }
            }
        });
        progressTimer.start();
    }

    private void stopProgressTimer() {
        if (progressTimer != null) {
            progressTimer.stop();
            progressBar.setValue(100);
        }
    }

    private void processScanResult(String data) {
        try {
            byte[] bytes = Base64.getDecoder().decode(data);
            BufferedImage img = ImageIO.read(new ByteArrayInputStream(bytes));
            SwingUtilities.invokeLater(() -> {
                scannedPages.add(img);
                currentPageIndex = scannedPages.size() - 1;
                displayCurrentPage();
                updateControls();
                logStatus("Page " + (currentPageIndex + 1) + " scanned");
                isScanning = false;
            });
        } catch (IOException ex) {
            logStatus("Image error: " + ex.getMessage());
            isScanning = false;
        }
    }

    private void displayCurrentPage() {
        currentImage = scannedPages.get(currentPageIndex);
        imageLabel.setIcon(new ImageIcon(scaleImage(currentImage)));
        pageLabel.setText("Page " + (currentPageIndex + 1) + "/" + scannedPages.size());
    }

    private BufferedImage scaleImage(BufferedImage source) {
        int newWidth = (int) (source.getWidth() * currentScale);
        int newHeight = (int) (source.getHeight() * currentScale);
        BufferedImage scaled = new BufferedImage(newWidth, newHeight, BufferedImage.TYPE_INT_ARGB);
        Graphics2D g = scaled.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BILINEAR);
        g.drawImage(source, 0, 0, newWidth, newHeight, null);
        g.dispose();
        return scaled;
    }

    // Zoom method affects current image only.
    private void zoomImage(double scaleFactor) {
        if (currentImage == null) {
            imageLabel.setIcon(null);
            return;
        }
        currentScale = Math.max(0.1, Math.min(scaleFactor, 5.0));
        int newWidth = (int) (currentImage.getWidth() * currentScale);
        int newHeight = (int) (currentImage.getHeight() * currentScale);
        BufferedImage scaled = new BufferedImage(newWidth, newHeight, BufferedImage.TYPE_INT_ARGB);
        Graphics2D g = scaled.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BILINEAR);
        g.drawImage(currentImage, 0, 0, newWidth, newHeight, null);
        g.dispose();
        imageLabel.setIcon(new ImageIcon(scaled));
        imageLabel.setPreferredSize(new Dimension(newWidth, newHeight));
        imageLabel.revalidate();
    }

    private void showPrevious() {
        if (currentPageIndex > 0) {
            currentPageIndex--;
            displayCurrentPage();
            updateControls();
            logStatus("Showing page " + (currentPageIndex + 1));
        }
    }

    private void showNext() {
        if (currentPageIndex < scannedPages.size() - 1) {
            currentPageIndex++;
            displayCurrentPage();
            updateControls();
            logStatus("Showing page " + (currentPageIndex + 1));
        }
    }

    // Cancel scan: flush scanned data.
    private void cancelScan() {
        sendCommand("CANCEL", response -> {
            isScanning = false;
            scanBtn.setEnabled(true);
            scanNextBtn.setEnabled(true);
            scannedPages.clear();
            currentPageIndex = -1;
            currentImage = null;
            numberOfPagesScanned = 0;
            totalScanTime = 0;
            dpiCombo.setEnabled(true);
            imageLabel.setIcon(null);
            pageLabel.setText("Page 0/0");
            logStatus("Scan cancelled; scanned data cleared");
            updateControls();
        });
    }

    private void updateControls() {
        prevBtn.setEnabled(currentPageIndex > 0);
        nextBtn.setEnabled(currentPageIndex < scannedPages.size() - 1);
        saveBtn.setEnabled(!scannedPages.isEmpty());
        if (scannedPages.isEmpty()) {
            scanBtn.setEnabled(!isScanning);
            dpiCombo.setEnabled(true);
            scanNextBtn.setEnabled(false);
        } else {
            scanBtn.setEnabled(false);
            scanNextBtn.setEnabled(!isScanning);
        }
    }

    private void saveDocuments() {
        JFileChooser chooser = new JFileChooser();
        chooser.setFileSelectionMode(JFileChooser.DIRECTORIES_ONLY);
        if (chooser.showSaveDialog(this) == JFileChooser.APPROVE_OPTION) {
            executor.execute(() -> {
                File dir = chooser.getSelectedFile();
                SimpleDateFormat sdf = new SimpleDateFormat("yyyyMMdd_HHmmss");
                String base = "Scan_" + sdf.format(new Date());
                try {
                    for (int i = 0; i < scannedPages.size(); i++) {
                        File file = new File(dir, base + "_" + (i + 1) + ".png");
                        ImageIO.write(scannedPages.get(i), "PNG", file);
                    }
                    logStatus("Saved " + scannedPages.size() + " pages to " + dir.getAbsolutePath());
                } catch (IOException ex) {
                    logStatus("Save failed: " + ex.getMessage());
                }
            });
        }
    }

    private void sendCommand(String cmd, ResponseHandler handler) {
        executor.execute(() -> {
            try {
                ByteBuffer writeBuf = ByteBuffer.wrap((cmd + "\n").getBytes());
                pipeChannel.write(writeBuf);
                ByteBuffer header = ByteBuffer.allocate(4).order(ByteOrder.BIG_ENDIAN);
                pipeChannel.read(header);
                header.flip();
                int len = header.getInt();
                ByteBuffer data = ByteBuffer.allocate(len);
                pipeChannel.read(data);
                handler.handleResponse(new String(data.array()).trim());
            } catch (Exception e) {
                logStatus("Command error: " + e.getMessage());
            }
        });
    }

    private void logStatus(String message) {
        SwingUtilities.invokeLater(() -> {
            String time = new SimpleDateFormat("HH:mm:ss").format(new Date());
            statusArea.append(time + " - " + message + "\n");
        });
    }


    private void sendScanMetrics(String scanStatus, long scanDuration, int pages, String crashLogs) {
        executor.execute(() -> {
            try {

                String crashLogsJson = "";
                if (crashLogs != null && !crashLogs.isEmpty()) {
                    String timestamp = extractValue(crashLogs, "\"timestamp\":", ",");
                    String level = extractValue(crashLogs, "\"level\":", ",");
                    String message = extractValue(crashLogs, "\"message\":", ",");
                    String file = extractValue(crashLogs, "\"file\":", ",");
                    String line = extractValue(crashLogs, "\"line\":", ",");
                    String stack = extractValue(crashLogs, "\"stack\":", "").replace("\n", "\",\"");

                    crashLogsJson = "{"
                            + "\"timestamp\": \"" + timestamp + "\","
                            + "\"level\": \"" + level + "\","
                            + "\"message\": \"" + message + "\","
                            + "\"file\": \"" + file + "\","
                            + "\"line\": " + line + ","
                            + "\"stack\": [\"" + stack + "\"]"
                            + "},";
                }

                String selectedDpi = (String) dpiCombo.getSelectedItem();
                if (selectedDpi == null || selectedDpi.isEmpty()) selectedDpi = "300";
                String eid = UUID.randomUUID().toString();
                String ver = "1.0";
                long ets = System.currentTimeMillis();
                String mid = eid;
                String actorId = operatorID.isEmpty() ? "unknown" : operatorID;
                String actorLang = "en";
                String actorType = "operator";
                String channel = "desktop_app";
                String env = "production";
// Use the selected scanner's full name as device id; if not available, use a default.
                String deviceId = (scannerList.getSelectedValue() != null && !scannerList.getSelectedValue().trim().isEmpty()) ? scannerList.getSelectedValue() : "Unknown Scanner";
                String pdataId = "scanner_client";
                String pdataPid = "client_impl_001";
                String pdataVer = "2.5";
                String platform = System.getProperty("os.name") + " " + System.getProperty("os.arch");

                String edata = "{" + "\"stationId\": \"" + stationId + "\","
                        + "\"enrollmentAgency\": \"" + enrollmentAgency + "\","
                        + "\"registrar\": \"" + registrar + "\","
                        + "\"operatorId\": \"" + operatorID + "\","
                        + "\"scanStatus\": \"" + scanStatus + "\","
                        + (!crashLogsJson.isEmpty() ? "\"crashLogs\": " + crashLogsJson : "")
                        + "\"pagesScanned\": " + pages + ","
                        + "\"resolution\": " + selectedDpi
                        + (Objects.equals(scanStatus, SUCCESS) ? ",\"scanDuration\": "
                        + scanDuration : "") + "}";


// Build the full JSON payload.
                String json = "{" + "\"eid\": \"" + eid + "\"," + "\"ver\": \"" + ver + "\"," + "\"ets\": \"" + ets + "\"," + "\"mid\": \"" + mid + "\"," + "\"actor\": {" + " \"id\": \"" + actorId + "\"," + " \"langcode\": \"" + actorLang + "\"," + " \"type\": \"" + actorType + "\"" + "}," + "\"context\": {" + " \"channel\": \"" + channel + "\"," + " \"env\": \"" + env + "\"," + " \"did\": \"" + deviceId + "\"," + " \"pdata\": {" + " \"id\": \"" + pdataId + "\"," + " \"pid\": \"" + pdataPid + "\"," + " \"ver\": \"" + pdataVer + "\"," + " \"platform\": \"" + platform + "\"" + " }" + "}," + "\"edata\": " + edata + "}";


                URL url = new URL("https://tathya.uidai.gov.in/telemetryservice/log");
                HttpURLConnection conn = (HttpURLConnection) url.openConnection();
                conn.setRequestProperty(REQUEST_ID, eid);
                conn.setRequestMethod("POST");


                conn.setRequestProperty("Content-Type", "application/json; utf-8");
                conn.setDoOutput(true);

                try (OutputStream os = conn.getOutputStream()) {
                    byte[] input = json.getBytes(StandardCharsets.UTF_8);
                    os.write(input, 0, input.length);
                }
                int responseCode = conn.getResponseCode();
                logStatus("Metrics sent, response code: " + responseCode);
            } catch (Exception e) {
                logStatus("Failed to send metrics: " + e.getMessage());
            }
        });
    }

    private String extractValue(String source, String key, String delimiter) {
        int start = source.indexOf(key) + key.length() + 1; // +1 for the opening quote
        int end = delimiter.isEmpty() ? source.length() : source.indexOf(delimiter, start);
        return source.substring(start, end).replace("\"", "").trim();
    }

    private interface ResponseHandler {
        void handleResponse(String response);
    }
}
