export const sampleRound = {
  title: "Scripted demo replay",
  config: {
    numPlayers: 4,
    startingCash: 350,
    potSize: 200,
    roundLengthMs: 30000,
    tickMs: 50,
    seed: 42
  },
  deckConfig: {
    hearts: 8,
    diamonds: 9,
    clubs: 8,
    spades: 10
  },
  goalSuit: "spades",
  players: [
    { id: 0, name: "Player 0", style: "manual" },
    { id: 1, name: "Player 1", style: "maker" },
    { id: 2, name: "Player 2", style: "taker" },
    { id: 3, name: "Player 3", style: "observer" }
  ],
  initialHands: [
    { playerId: 0, hand: { hearts: 3, diamonds: 2, clubs: 2, spades: 1 } },
    { playerId: 1, hand: { hearts: 1, diamonds: 4, clubs: 2, spades: 2 } },
    { playerId: 2, hand: { hearts: 2, diamonds: 1, clubs: 3, spades: 3 } },
    { playerId: 3, hand: { hearts: 2, diamonds: 2, clubs: 1, spades: 4 } }
  ],
  events: [
    { id: 1, timeMs: 0, type: "RoundStarted", public: true },
    {
      id: 2,
      timeMs: 0,
      type: "PrivateHandDealt",
      playerId: 0,
      dealtHand: { hearts: 3, diamonds: 2, clubs: 2, spades: 1 },
      public: false
    },
    {
      id: 3,
      timeMs: 0,
      type: "PrivateHandDealt",
      playerId: 1,
      dealtHand: { hearts: 1, diamonds: 4, clubs: 2, spades: 2 },
      public: false
    },
    {
      id: 4,
      timeMs: 0,
      type: "PrivateHandDealt",
      playerId: 2,
      dealtHand: { hearts: 2, diamonds: 1, clubs: 3, spades: 3 },
      public: false
    },
    {
      id: 5,
      timeMs: 0,
      type: "PrivateHandDealt",
      playerId: 3,
      dealtHand: { hearts: 2, diamonds: 2, clubs: 1, spades: 4 },
      public: false
    },
    { id: 6, timeMs: 100, type: "BidPlaced", playerId: 0, suit: "hearts", price: 5, quoteId: 1 },
    { id: 7, timeMs: 150, type: "OfferPlaced", playerId: 1, suit: "hearts", price: 8, quoteId: 2 },
    { id: 8, timeMs: 200, type: "BidPlaced", playerId: 2, suit: "spades", price: 6, quoteId: 3 },
    { id: 9, timeMs: 250, type: "OfferPlaced", playerId: 3, suit: "diamonds", price: 7, quoteId: 4 },
    { id: 10, timeMs: 300, type: "QuoteCancelled", playerId: 0, suit: "hearts", quoteId: 1 },
    {
      id: 11,
      timeMs: 400,
      type: "TradeExecuted",
      suit: "hearts",
      price: 8,
      quoteId: 2,
      buyer: 2,
      seller: 1
    },
    { id: 12, timeMs: 400, type: "QuotesCleared" },
    {
      id: 13,
      timeMs: 500,
      type: "CommandRejected",
      playerId: 0,
      reason: "AcceptBid: quote not found or inactive"
    },
    { id: 14, timeMs: 600, type: "BidPlaced", playerId: 0, suit: "clubs", price: 10, quoteId: 5 },
    {
      id: 15,
      timeMs: 650,
      type: "CommandRejected",
      playerId: 0,
      reason: "PlaceOffer: negative price"
    },
    { id: 16, timeMs: 700, type: "BidPlaced", playerId: 1, suit: "clubs", price: 9, quoteId: 6 },
    { id: 17, timeMs: 1300, type: "OfferPlaced", playerId: 2, suit: "clubs", price: 11, quoteId: 7 },
    {
      id: 18,
      timeMs: 1600,
      type: "TradeExecuted",
      suit: "clubs",
      price: 9,
      quoteId: 6,
      buyer: 1,
      seller: 2
    },
    { id: 19, timeMs: 1600, type: "QuotesCleared" },
    { id: 20, timeMs: 30000, type: "RoundEnded" }
  ]
};
